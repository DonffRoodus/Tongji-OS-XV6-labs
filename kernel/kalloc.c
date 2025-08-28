// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

// Per-CPU free lists to reduce lock contention.
// Each CPU has its own lock and freelist. When a CPU's list is empty
// it will attempt to steal half of the pages from another CPU.
struct {
  struct spinlock lock;      // protects this freelist
  struct run *freelist;      // linked list of free runs (pages)
  int count;                 // approximate number of pages in list
} kmem[NCPU];

// (rotation removed to keep stealing logic minimal)

// Per-CPU rotating steal offset to spread victim selection.
static uint prng_state[NCPU];  // simple per-CPU xorshift state for randomizing victim selection
static int steal_cooldown[NCPU]; // remaining local allocations before next batch steal
static int last_victim[NCPU];    // last victim id used for batch stealing

static inline uint
next_rand(int id)
{
  uint x = prng_state[id];
  if(x == 0) x = 0x12345678 + id; // ensure non-zero seed
  // xorshift32
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  prng_state[id] = x;
  return x;
}

static char kmemlocknames[NCPU][8]; // e.g., "kmem0", ...

void
kinit()
{
  for(int i = 0; i < NCPU; i++) {
    kmemlocknames[i][0]='k'; kmemlocknames[i][1]='m'; kmemlocknames[i][2]='e'; kmemlocknames[i][3]='m';
    kmemlocknames[i][4]='0'+i; kmemlocknames[i][5]='\0';
    initlock(&kmem[i].lock, kmemlocknames[i]);
  kmem[i].freelist = 0;
  kmem[i].count = 0;
  prng_state[i] = 0xCAFEBABE ^ (i*0x9e3779b9);
  steal_cooldown[i] = 0;
  last_victim[i] = -1;
  }
  // Initialize all free memory; distribute across CPUs by page index to reduce early stealing.
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE) {
    int id = ((uint64)p / PGSIZE) % NCPU; // home list by phys page number
    struct run *r = (struct run*)p;
    memset(p,1,PGSIZE);
    r->next = kmem[id].freelist;
    kmem[id].freelist = r;
    kmem[id].count++;
  }
}

void
kfree(void *pa)
{
  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");
  memset(pa,1,PGSIZE);
  struct run *r = (struct run*)pa;
  // Return page to current CPU list for locality and to reduce cross-CPU locking.
  push_off();
  int id = cpuid();
  pop_off();
  acquire(&kmem[id].lock);
  r->next = kmem[id].freelist;
  kmem[id].freelist = r;
  kmem[id].count++;
  release(&kmem[id].lock);
}

// Allocator proper
void *
kalloc(void)
{
  struct run *r = 0;
  push_off();
  int id = cpuid();
  pop_off();

  // Fast path: allocate from local freelist.
  acquire(&kmem[id].lock);
  if((r = kmem[id].freelist) != 0) {
    kmem[id].freelist = r->next;
    kmem[id].count--;
    release(&kmem[id].lock);
    if(steal_cooldown[id] > 0)
      steal_cooldown[id]--; // decrement cooldown as we service local allocations
    goto done;
  }
  release(&kmem[id].lock);

  // Slow path: steal a small chunk of another CPU's free pages.
  if(NCPU > 1) {
  // Randomize starting offset to avoid synchronized victim focus.
  int start_off = next_rand(id) % (NCPU - 1);
  const int HUGE_THRESH = 64; // threshold for batch stealing consideration
    // Pass 1: pick largest suitable victim (>= HUGE_THRESH) avoiding the previous victim if cooldown active.
    int victim = -1; int bestcount = 0;
    for(int attempt = 0; attempt < NCPU-1; attempt++) {
      int off = 1 + ((start_off + attempt) % (NCPU - 1));
      int v = (id + off) % NCPU;
      int c = kmem[v].count;
      if(c >= HUGE_THRESH) {
        if(steal_cooldown[id] > 0 && v == last_victim[id])
          continue; // avoid hammering the same victim repeatedly
        if(c > bestcount) { victim = v; bestcount = c; }
      }
    }
    if(victim != -1) {
      acquire(&kmem[victim].lock);
      int avail = kmem[victim].count;
      if(avail >= HUGE_THRESH && kmem[victim].freelist) {
        int move; // moderate batch sizes to reduce victim lock hold time
        if(avail >= 512) move = 64;
        else if(avail >= 256) move = 48;
        else if(avail >= 128) move = 32;
        else /* >= 64 */ move = 16;
        if(move < 1) move = 1;
        struct run *head = kmem[victim].freelist;
        struct run *tail = head;
        for(int j=1; j<move && tail->next; j++) tail = tail->next;
        kmem[victim].freelist = tail->next;
        tail->next = 0;
        kmem[victim].count -= move;
        release(&kmem[victim].lock);

        acquire(&kmem[id].lock);
        tail->next = kmem[id].freelist;
        kmem[id].freelist = head;
        kmem[id].count += move;
        r = kmem[id].freelist;
        kmem[id].freelist = r->next;
        kmem[id].count--;
        release(&kmem[id].lock);
  last_victim[id] = victim;
  steal_cooldown[id] = move * 2 + 8; // longer cooldown to spread batch victim selection
      } else {
        release(&kmem[victim].lock);
      }
    }
  // Pass 2: if still nothing (or no suitable batch victim), steal a single page from any non-empty list.
    if(r == 0) {
      for(int attempt = 0; attempt < NCPU-1 && r==0; attempt++) {
        int off = 1 + ((start_off + attempt) % (NCPU - 1));
        int v = (id + off) % NCPU;
        if(kmem[v].count == 0) continue;
        if(steal_cooldown[id] > 0 && v == last_victim[id]) continue; // avoid hammering same victim
        acquire(&kmem[v].lock);
        if(kmem[v].freelist) {
          r = kmem[v].freelist;
          kmem[v].freelist = r->next;
          kmem[v].count--;
          release(&kmem[v].lock);
          break;
        }
        release(&kmem[v].lock);
      }
    }
  }

done:
  if(r)
    memset((char*)r, 5, PGSIZE);
  return (void*)r;
}
