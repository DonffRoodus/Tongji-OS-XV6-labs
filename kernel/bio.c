// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"

// Reworked buffer cache with hash buckets to reduce lock contention.
// We keep a global array of bufs (size NBUF) and a hash table mapping
// (dev, blockno) to a linked list of bufs in that bucket. Each bucket
// has its own spinlock named "bcache.bucket" (unique naming not required
// but consistent naming prefix helps stats). We do not implement LRU;
// on a miss we search for any buffer with refcnt == 0 to recycle.
// To avoid races we may temporarily acquire the global bcache.lock
// during allocation/eviction but ordinary hits only take the bucket lock.

// Increase bucket count to reduce collisions and contention; 47 is prime.
#define NBUCKET 47

struct bucket {
  struct spinlock lock;      // protects this bucket's list
  struct buf *head;          // singly-linked list of bufs in bucket
};

struct {
  struct buf buf[NBUF];
  struct bucket buckets[NBUCKET];
} bcache;

static inline uint
hash(uint dev, uint blockno) {
  return (dev ^ blockno) % NBUCKET;
}

void
binit(void)
{
  for(int i = 0; i < NBUCKET; i++) {
    initlock(&bcache.buckets[i].lock, "bcache.bucket");
    bcache.buckets[i].head = 0;
  }
  // Distribute buffers round-robin across buckets to reduce early contention.
  int idx = 0;
  for(struct buf *b = bcache.buf; b < bcache.buf+NBUF; b++, idx++) {
    b->dev = 0;
    b->blockno = 0;
    b->valid = 0;
    b->refcnt = 0;
    b->next = 0;
    b->prev = 0; // unused now
    initsleeplock(&b->lock, "buffer");
    int bucket = idx % NBUCKET;
    acquire(&bcache.buckets[bucket].lock);
    b->next = bcache.buckets[bucket].head;
    bcache.buckets[bucket].head = b;
    release(&bcache.buckets[bucket].lock);
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;
  uint h = hash(dev, blockno);
  // 1. Look for cached buffer in its bucket.
  acquire(&bcache.buckets[h].lock);
  for(b = bcache.buckets[h].head; b; b = b->next) {
    if(b->dev == dev && b->blockno == blockno) {
      b->refcnt++;
      release(&bcache.buckets[h].lock);
      acquiresleep(&b->lock);
      return b;
    }
  }
  release(&bcache.buckets[h].lock);

  // 2. Allocate / recycle. Loop to handle rare race of duplicate insert.
  while(1){
    struct buf *victim = 0; int vbucket = -1;
    // Find a victim (refcnt==0) in some bucket, detaching it.
    for(int bi = 0; bi < NBUCKET && victim == 0; bi++) {
      acquire(&bcache.buckets[bi].lock);
      // While holding a bucket lock that is our target, re-check for existing buf.
      if(bi == (int)h) {
        for(b = bcache.buckets[h].head; b; b = b->next) {
          if(b->dev == dev && b->blockno == blockno) {
            b->refcnt++;
            release(&bcache.buckets[bi].lock);
            acquiresleep(&b->lock);
            return b;
          }
        }
      }
      struct buf **pp = &bcache.buckets[bi].head;
      while(*pp) {
        if((*pp)->refcnt == 0) { // choose this victim
          victim = *pp;
          *pp = victim->next; // detach
          vbucket = bi;
          break;
        }
        pp = &(*pp)->next;
      }
      release(&bcache.buckets[bi].lock);
    }
    if(victim == 0)
      panic("bget: no buffers");

    // Initialize victim privately.
    victim->dev = dev;
    victim->blockno = blockno;
    victim->valid = 0;
    victim->refcnt = 1;

    // Insert into destination bucket, resolving race if someone else inserted meanwhile.
    acquire(&bcache.buckets[h].lock);
    for(b = bcache.buckets[h].head; b; b = b->next) {
      if(b->dev == dev && b->blockno == blockno) {
        // Another thread beat us. Return victim to its original bucket free list.
        b->refcnt++;
        release(&bcache.buckets[h].lock);
        acquire(&bcache.buckets[vbucket].lock);
        victim->refcnt = 0;
        victim->next = bcache.buckets[vbucket].head;
        bcache.buckets[vbucket].head = victim;
        release(&bcache.buckets[vbucket].lock);
        acquiresleep(&b->lock);
        return b;
      }
    }
    // No duplicate; link victim.
    victim->next = bcache.buckets[h].head;
    bcache.buckets[h].head = victim;
    release(&bcache.buckets[h].lock);
    acquiresleep(&victim->lock);
    return victim;
  }
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");
  releasesleep(&b->lock);
  // decrement refcnt under its bucket lock
  uint h = hash(b->dev, b->blockno);
  acquire(&bcache.buckets[h].lock);
  if(b->refcnt == 0)
    panic("brelse ref underflow");
  b->refcnt--;
  release(&bcache.buckets[h].lock);
}

void
bpin(struct buf *b) {
  uint h = hash(b->dev, b->blockno);
  acquire(&bcache.buckets[h].lock);
  b->refcnt++;
  release(&bcache.buckets[h].lock);
}

void
bunpin(struct buf *b) {
  uint h = hash(b->dev, b->blockno);
  acquire(&bcache.buckets[h].lock);
  b->refcnt--;
  release(&bcache.buckets[h].lock);
}


