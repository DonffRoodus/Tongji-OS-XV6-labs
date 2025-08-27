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

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

#ifdef LAB_PGTBL
// Simple superpage allocator: carve a few 2MB-aligned regions from the top of memory.
// We'll maintain a free list of 2MB chunks.
struct superrun { struct superrun *next; };
static struct {
  struct spinlock lock;
  struct superrun *freelist;
} supermem;
#define NSUPER 8
static void superinit(void)
{
  initlock(&supermem.lock, "supermem");
  // choose a region near PHYSTOP - (NSUPER * 2MB)
  uint64 total = (uint64)PHYSTOP - (uint64)end;
  uint64 need = (uint64)NSUPER * SUPERPGSIZE;
  if(total < need)
    return; // not enough, ignore
  uint64 base = PGROUNDUP((uint64)end + (total - need));
  // align base to 2MB
  base = (base + SUPERPGSIZE - 1) & ~(SUPERPGSIZE - 1);
  // Remove these pages from kmem freelist so they are not handed out as normal pages.
  acquire(&kmem.lock);
  struct run **pp = &kmem.freelist;
  while(*pp){
    uint64 addr = (uint64)*pp;
    if(addr >= base && addr < base + need){
      struct run *victim = *pp;
      *pp = victim->next; // unlink
      continue;
    }
    pp = &((*pp)->next);
  }
  release(&kmem.lock);
  for(int i=0;i<NSUPER;i++){
    struct superrun *r = (struct superrun*)(base + i*SUPERPGSIZE);
    // chain into freelist
    r->next = supermem.freelist;
    supermem.freelist = r;
  }
}

void *
superalloc(void)
{
  acquire(&supermem.lock);
  struct superrun *r = supermem.freelist;
  if(r)
    supermem.freelist = r->next;
  release(&supermem.lock);
  if(r)
    memset((char*)r, 5, SUPERPGSIZE);
  return (void*)r;
}

void
superfree(void *pa)
{
  if(((uint64)pa % SUPERPGSIZE) != 0)
    panic("superfree alignment");
  memset(pa, 1, SUPERPGSIZE);
  struct superrun *r = (struct superrun*)pa;
  acquire(&supermem.lock);
  r->next = supermem.freelist;
  supermem.freelist = r;
  release(&supermem.lock);
}
#endif

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  freerange(end, (void*)PHYSTOP);
#ifdef LAB_PGTBL
  superinit();
#endif
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r)
    kmem.freelist = r->next;
  release(&kmem.lock);

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}
