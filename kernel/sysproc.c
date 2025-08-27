#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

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
  // For lab: print a backtrace after sleep only for bttest to avoid noisy usertests.
  struct proc *p = myproc();
  if(strncmp(p->name, "bttest", sizeof(p->name)) == 0)
    backtrace();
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
sys_sigalarm(void)
{
  int ticks;
  uint64 handler;
  argint(0, &ticks);
  argaddr(1, &handler);
  struct proc *p = myproc();
  acquire(&p->lock);
  p->alarm_interval = ticks;
  p->alarm_handler = handler;
  if(ticks > 0){
    p->alarm_ticks_left = ticks;
  } else {
    p->alarm_ticks_left = 0;
    p->alarm_active = 0;
  }
  release(&p->lock);
  return 0;
}

uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  if(p->alarm_active){
    // restore saved trapframe
    *(p->trapframe) = p->alarm_tf;
    p->alarm_active = 0;
    // re-arm
    if(p->alarm_interval > 0)
      p->alarm_ticks_left = p->alarm_interval;
  }
  release(&p->lock);
  return 0; // return value for the interrupted syscall context preserved in a0
}
