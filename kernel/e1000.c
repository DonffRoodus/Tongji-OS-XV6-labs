#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "e1000_dev.h"

#define TX_RING_SIZE 16
static struct tx_desc tx_ring[TX_RING_SIZE] __attribute__((aligned(16)));
static char *tx_bufs[TX_RING_SIZE];

#define RX_RING_SIZE 16
static struct rx_desc rx_ring[RX_RING_SIZE] __attribute__((aligned(16)));
static char *rx_bufs[RX_RING_SIZE];

// remember where the e1000's registers live.
static volatile uint32 *regs;

struct spinlock e1000_lock;

// called by pci_init().
// xregs is the memory address at which the
// e1000's registers are mapped.
void
e1000_init(uint32 *xregs)
{
  int i;

  initlock(&e1000_lock, "e1000");

  regs = xregs;

  // Reset the device
  regs[E1000_IMS] = 0; // disable interrupts
  regs[E1000_CTL] |= E1000_CTL_RST;
  regs[E1000_IMS] = 0; // redisable interrupts
  __sync_synchronize();

  // [E1000 14.5] Transmit initialization
  memset(tx_ring, 0, sizeof(tx_ring));
  for (i = 0; i < TX_RING_SIZE; i++) {
    tx_ring[i].status = E1000_TXD_STAT_DD;
    tx_bufs[i] = 0;
  }
  regs[E1000_TDBAL] = (uint64) tx_ring;
  if(sizeof(tx_ring) % 128 != 0)
    panic("e1000");
  regs[E1000_TDLEN] = sizeof(tx_ring);
  regs[E1000_TDH] = regs[E1000_TDT] = 0;
  
  // [E1000 14.4] Receive initialization
  memset(rx_ring, 0, sizeof(rx_ring));
  for (i = 0; i < RX_RING_SIZE; i++) {
    rx_bufs[i] = kalloc();
    if (!rx_bufs[i])
      panic("e1000");
    rx_ring[i].addr = (uint64) rx_bufs[i];
  }
  regs[E1000_RDBAL] = (uint64) rx_ring;
  if(sizeof(rx_ring) % 128 != 0)
    panic("e1000");
  regs[E1000_RDH] = 0;
  regs[E1000_RDT] = RX_RING_SIZE - 1;
  regs[E1000_RDLEN] = sizeof(rx_ring);

  // filter by qemu's MAC address, 52:54:00:12:34:56
  regs[E1000_RA] = 0x12005452;
  regs[E1000_RA+1] = 0x5634 | (1<<31);
  // multicast table
  for (int i = 0; i < 4096/32; i++)
    regs[E1000_MTA + i] = 0;

  // transmitter control bits.
  regs[E1000_TCTL] = E1000_TCTL_EN |  // enable
    E1000_TCTL_PSP |                  // pad short packets
    (0x10 << E1000_TCTL_CT_SHIFT) |   // collision stuff
    (0x40 << E1000_TCTL_COLD_SHIFT);
  regs[E1000_TIPG] = 10 | (8<<10) | (6<<20); // inter-pkt gap

  // receiver control bits.
  regs[E1000_RCTL] = E1000_RCTL_EN | // enable receiver
    E1000_RCTL_BAM |                 // enable broadcast
    E1000_RCTL_SZ_2048 |             // 2048-byte rx buffers
    E1000_RCTL_SECRC;                // strip CRC
  
  // ask e1000 for receive interrupts.
  regs[E1000_RDTR] = 0; // interrupt after every received packet (no timer)
  regs[E1000_RADV] = 0; // interrupt after every packet (no timer)
  regs[E1000_IMS] = (1 << 7); // RXDW -- Receiver Descriptor Write Back
}

int
e1000_transmit(char *buf, int len)
{
  acquire(&e1000_lock);

  if(len > DATA_MAX){
    release(&e1000_lock);
    return -1;
  }

  // index of next descriptor to fill
  uint32 tdt = regs[E1000_TDT];
  struct tx_desc *desc = &tx_ring[tdt];

  // If hardware hasn't finished with this descriptor, ring is full.
  if((desc->status & E1000_TXD_STAT_DD) == 0){
    release(&e1000_lock);
    return -1;
  }

  // Free previous buffer, if any.
  if(tx_bufs[tdt]){
    kfree(tx_bufs[tdt]);
    tx_bufs[tdt] = 0;
  }

  // Program descriptor.
  desc->addr = (uint64)buf;
  desc->length = len;
  desc->cso = 0;
  desc->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_RS; // single descriptor packet
  desc->status = 0; // give to hardware
  desc->css = 0;
  desc->special = 0;
  tx_bufs[tdt] = buf; // remember to free when descriptor done next time we reuse

  // Advance tail pointer.
  regs[E1000_TDT] = (tdt + 1) % TX_RING_SIZE;

  release(&e1000_lock);
  return 0;
}

static void
e1000_recv(void)
{
  for(;;){
    acquire(&e1000_lock);
    uint32 next = (regs[E1000_RDT] + 1) % RX_RING_SIZE;
    struct rx_desc *desc = &rx_ring[next];
    if((desc->status & E1000_RXD_STAT_DD) == 0){
      // no more received packets
      release(&e1000_lock);
      break;
    }
    if((desc->status & E1000_RXD_STAT_EOP) == 0){
      // we don't expect multi-descriptor packets in this lab
      // drop it
      desc->status = 0;
      release(&e1000_lock);
      continue;
    }

    char *buf = rx_bufs[next];
    int len = desc->length; // already stripped of CRC due to SECRC

    // allocate replacement buffer before handing packet upward.
    char *newbuf = kalloc();
    if(newbuf == 0){
      // Out of memory: can't safely hand off the current buffer since
      // hardware would have nowhere to DMA the next packet. Leave the
      // descriptor (and buffer) untouched; try again later.
      release(&e1000_lock);
      break;
    }
    rx_bufs[next] = newbuf;
    desc->addr = (uint64)newbuf;
    desc->status = 0; // give back to hardware
    // update tail so hardware can use this descriptor again
    regs[E1000_RDT] = next;
  release(&e1000_lock);

    // hand packet up (outside lock since net_rx may transmit)
  // (debug prints removed for cleanliness)
    net_rx(buf, len);
  }

}

void
e1000_intr(void)
{
  // tell the e1000 we've seen this interrupt;
  // without this the e1000 won't raise any
  // further interrupts.
  regs[E1000_ICR] = 0xffffffff;

  e1000_recv();
}
