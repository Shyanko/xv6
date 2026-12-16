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
} kmem[NCPU];

void
kinit()
{
  for(int cpu = 0; cpu < NCPU; cpu++)
    initlock(&kmem[cpu].lock, "kmem");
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

// Free the page of physical memory pointed at by v,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *page;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  page = (struct run*)pa;

  push_off();
  int cpu = cpuid();
  acquire(&kmem[cpu].lock);
  page->next = kmem[cpu].freelist;
  kmem[cpu].freelist = page;
  release(&kmem[cpu].lock);
  pop_off();
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *page;

  push_off();
  int cpu = cpuid();
  acquire(&kmem[cpu].lock);
  page = kmem[cpu].freelist;
  if(page)
    kmem[cpu].freelist = page->next;
  release(&kmem[cpu].lock);

  for(int offset = 1; page == 0 && offset < NCPU; offset++){
    int donor = (cpu + offset) % NCPU;
    acquire(&kmem[donor].lock);
    page = kmem[donor].freelist;
    struct run *tail = page;
    if(page){
      for(int count = 1; count < 32 && tail->next; count++)
        tail = tail->next;
      kmem[donor].freelist = tail->next;
      tail->next = 0;
    }
    release(&kmem[donor].lock);

    if(page && page->next){
      acquire(&kmem[cpu].lock);
      tail->next = kmem[cpu].freelist;
      kmem[cpu].freelist = page->next;
      release(&kmem[cpu].lock);
    }
  }
  pop_off();

  if(page)
    memset((char*)page, 5, PGSIZE);
  return (void*)page;
}
