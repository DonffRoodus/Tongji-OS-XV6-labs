#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "fcntl.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  exit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return fork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return wait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int n;

  argint(0, &n);
  addr = myproc()->sz;
  if(growproc(n) < 0)
    return -1;
  return addr;
}

uint64
sys_sleep(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

uint64
sys_mmap(void)
{
  uint64 addr; // ignored parameter from user
  size_t len;
  int prot;
  int flags;
  int fd;
  off_t off; // must be zero per lab
  argaddr(0, &addr);
  argaddr(1, (uint64*)&len);
  argint(2, &prot);
  argint(3, &flags);
  argint(4, &fd);
  argaddr(5, (uint64*)&off);
  if(off != 0) return -1ULL;
  struct proc *p = myproc();
  if(fd < 0 || fd >= NOFILE) return -1ULL;
  struct file *f = p->ofile[fd];
  if(f == 0) return -1ULL;
  // permission checks
  if((prot & PROT_WRITE) && f->writable == 0 && (flags & MAP_PRIVATE)==0)
    return -1ULL; // can't have shared writable mapping for non-writable file
  if((prot & PROT_WRITE) && f->writable == 0 && (flags & MAP_SHARED))
    return -1ULL;
  if((prot & PROT_WRITE) && f->writable == 0 && (flags & MAP_PRIVATE)==0)
    return -1ULL;
  // find free VMA slot
  int i;
  for(i=0;i<NVMA;i++) if(!p->vmas[i].valid) break;
  if(i==NVMA) return -1ULL;
  // choose mapping address: place after current sz and all existing VMAs
  uint64 base = PGROUNDUP(p->sz);
  for(int j=0;j<NVMA;j++){
    if(p->vmas[j].valid){
      uint64 end = PGROUNDUP(p->vmas[j].addr + p->vmas[j].length);
      if(end > base) base = end;
    }
  }
  // don't extend sz; mappings live above sz but below TRAPFRAME
  // ensure we don't overlap TRAPFRAME
  if(base + len >= TRAPFRAME) return -1ULL;
  struct vma *v = &p->vmas[i];
  v->addr = base;
  v->length = len;
  v->prot = prot;
  v->flags = flags;
  v->filesz = f->ip->size; // inode size snapshot
  v->fileoff = 0;
  v->f = filedup(f); // hold ref
  v->valid = 1;
  return base;
}

uint64
sys_munmap(void)
{
  uint64 addr; size_t len;
  argaddr(0, &addr);
  argaddr(1, (uint64*)&len);
  struct proc *p = myproc();
  // find VMA containing range
  for(int i=0;i<NVMA;i++){
    struct vma *v=&p->vmas[i];
    if(!v->valid) continue;
    if(addr >= v->addr && addr < v->addr + v->length){
      if(addr+len > v->addr + v->length) return -1; // range too large
      // unmap pages covering [addr, addr+len)
      uint64 a0 = PGROUNDDOWN(addr);
      uint64 aend = PGROUNDUP(addr+len);
      for(uint64 a=a0; a < aend; a += PGSIZE){
        pte_t *pte = walk(p->pagetable, a, 0);
        if(pte && (*pte & PTE_V)){
          uint64 pa = PTE2PA(*pte);
          if((v->flags & MAP_SHARED) && (v->prot & PROT_WRITE)){
            begin_op();
            ilock(v->f->ip);
            uint off = (a - v->addr) + v->fileoff;
            uint n = PGSIZE;
            if(off + n > v->filesz){
              if(off >= v->filesz) n = 0; else n = v->filesz - off;
            }
            if(n>0)
              writei(v->f->ip, 0, pa, off, n);
            iunlock(v->f->ip);
            end_op();
          }
          kfree((void*)pa);
          *pte = 0;
        }
      }
      // adjust or free VMA: only support unmap from start or end or whole
      if(addr == v->addr && len == v->length){
        fileclose(v->f);
        v->valid=0;
      } else if(addr == v->addr){
        v->addr += len;
        v->fileoff += len; // shift file offset forward
        v->length -= len;
      } else if(addr+len == v->addr + v->length){
        v->length -= len;
      } else {
        return -1; // middle unmap not supported per lab assumption
      }
      return 0;
    }
  }
  return -1;
}
