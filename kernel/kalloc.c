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
  int refcnt[(PHYSTOP - KERNBASE) / PGSIZE]; // reference count per physical page
} kmem;

// translate physical address to refcnt index
static inline int
pa2idx(uint64 pa)
{
  return (pa - KERNBASE) / PGSIZE;
}

int
get_refcnt(uint64 pa)
{
  int idx = pa2idx(pa);
  if(idx < 0 || idx >= (int)NELEM(kmem.refcnt))
    return 0;
  return kmem.refcnt[idx];
}

void
incref(uint64 pa)
{
  int idx = pa2idx(pa);
  acquire(&kmem.lock);
  if(idx >= 0 && idx < (int)NELEM(kmem.refcnt))
    kmem.refcnt[idx]++;
  release(&kmem.lock);
}

// decrement ref count; return new value
int
decref(uint64 pa)
{
  int idx = pa2idx(pa);
  int v = 0;
  acquire(&kmem.lock);
  if(idx >= 0 && idx < (int)NELEM(kmem.refcnt)){
    if(kmem.refcnt[idx] <= 0)
      panic("decref");
    kmem.refcnt[idx]--;
    v = kmem.refcnt[idx];
  }
  release(&kmem.lock);
  return v;
}

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  freerange(end, (void*)PHYSTOP);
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
  int idx = pa2idx((uint64)pa);
  acquire(&kmem.lock);
  if(idx < 0 || idx >= (int)NELEM(kmem.refcnt)){
    release(&kmem.lock);
    panic("kfree idx");
  }
  if(kmem.refcnt[idx] == 0){
    // initialization path: page being added to freelist first time
  } else if(kmem.refcnt[idx] > 1){
    kmem.refcnt[idx]--;
    release(&kmem.lock);
    return; // still referenced elsewhere
  } else if(kmem.refcnt[idx] == 1){
    kmem.refcnt[idx] = 0; // will free now
  }
  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);
  r = (struct run*)pa;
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
  if(r){
    // initial reference count is 1
    int idx = pa2idx((uint64)r);
    acquire(&kmem.lock);
    kmem.refcnt[idx] = 1;
    release(&kmem.lock);
  }
  return (void*)r;
}
