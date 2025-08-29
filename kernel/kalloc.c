// Physical memory allocator, per-CPU.
// Each CPU has a list of free pages, holding 4KB blocks.
// Methods are kalloc, kfree, kinit.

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
} kmem[NCPU];

void
kinit()
{
  for (int i = 0; i < NCPU; i++) {
    initlock(&kmem[i].lock, "kmem");
  }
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

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  push_off();
  int c = cpuid();
  acquire(&kmem[c].lock);
  r->next = kmem[c].freelist;
  kmem[c].freelist = r;
  release(&kmem[c].lock);
  pop_off();
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void*
kalloc(void)
{
  struct run *r;

  push_off();
  int c = cpuid();
  acquire(&kmem[c].lock);
  r = kmem[c].freelist;
  if (r) {
    kmem[c].freelist = r->next;
  }
  release(&kmem[c].lock);

  if (r == 0) {
    // Local list is empty, steal from another CPU.
    for (int i = 1; i < NCPU; i++) {
      int victim_cpu = (c + i) % NCPU;
      acquire(&kmem[victim_cpu].lock);
      struct run *stolen_list = kmem[victim_cpu].freelist;
      if (stolen_list) {
        kmem[victim_cpu].freelist = 0; // Steal everything.
        release(&kmem[victim_cpu].lock);

        // We now own stolen_list. Take one page for ourselves
        // and put the rest on our local freelist.
        r = stolen_list;
        
        acquire(&kmem[c].lock);
        kmem[c].freelist = stolen_list->next;
        release(&kmem[c].lock);
        
        break; // Succeeded.
      }
      release(&kmem[victim_cpu].lock);
    }
  }
  
  pop_off();

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}
