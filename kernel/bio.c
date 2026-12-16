// Buffer cache.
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

#define NBUCKET 13

struct bucket {
  struct spinlock lock;
  struct buf *head;
};

struct {
  struct spinlock recycle_lock;
  struct bucket buckets[NBUCKET];
  struct buf buf[NBUF];
  uint next_victim;
} bcache;

void
binit(void)
{
  initlock(&bcache.recycle_lock, "bcache.recycle");
  for(int index = 0; index < NBUCKET; index++)
    initlock(&bcache.buckets[index].lock, "bcache.bucket");

  for(int index = 0; index < NBUF; index++){
    struct buf *buffer = &bcache.buf[index];
    struct bucket *bucket = &bcache.buckets[index % NBUCKET];
    initsleeplock(&buffer->lock, "buffer");
    buffer->dev = (uint)-1;
    buffer->blockno = index;
    buffer->next = bucket->head;
    bucket->head = buffer;
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct bucket *target = &bcache.buckets[blockno % NBUCKET];
  struct buf *buffer;

  acquire(&target->lock);
  for(buffer = target->head; buffer; buffer = buffer->next){
    if(buffer->dev == dev && buffer->blockno == blockno){
      buffer->refcnt++;
      release(&target->lock);
      acquiresleep(&buffer->lock);
      return buffer;
    }
  }
  release(&target->lock);

  acquire(&bcache.recycle_lock);
  acquire(&target->lock);
  for(buffer = target->head; buffer; buffer = buffer->next){
    if(buffer->dev == dev && buffer->blockno == blockno){
      buffer->refcnt++;
      release(&target->lock);
      release(&bcache.recycle_lock);
      acquiresleep(&buffer->lock);
      return buffer;
    }
  }
  release(&target->lock);

  for(int offset = 0; offset < NBUF; offset++){
    uint index = (bcache.next_victim + offset) % NBUF;
    buffer = &bcache.buf[index];
    struct bucket *source = &bcache.buckets[buffer->blockno % NBUCKET];
    acquire(&source->lock);
    if(buffer->refcnt != 0){
      release(&source->lock);
      continue;
    }

    struct buf **link = &source->head;
    while(*link != buffer)
      link = &(*link)->next;
    *link = buffer->next;
    buffer->refcnt = 1;
    release(&source->lock);

    buffer->dev = dev;
    buffer->blockno = blockno;
    buffer->valid = 0;

    acquire(&target->lock);
    buffer->next = target->head;
    target->head = buffer;
    release(&target->lock);
    bcache.next_victim = (index + 1) % NBUF;
    release(&bcache.recycle_lock);

    acquiresleep(&buffer->lock);
    return buffer;
  }
  release(&bcache.recycle_lock);
  panic("bget: no buffers");
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *buffer = bget(dev, blockno);
  if(!buffer->valid){
    virtio_disk_rw(buffer->dev, buffer, 0);
    buffer->valid = 1;
  }
  return buffer;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *buffer)
{
  if(!holdingsleep(&buffer->lock))
    panic("bwrite");
  virtio_disk_rw(buffer->dev, buffer, 1);
}

// Release a locked buffer.
void
brelse(struct buf *buffer)
{
  if(!holdingsleep(&buffer->lock))
    panic("brelse");

  releasesleep(&buffer->lock);
  struct bucket *bucket = &bcache.buckets[buffer->blockno % NBUCKET];
  acquire(&bucket->lock);
  buffer->refcnt--;
  release(&bucket->lock);
}

void
bpin(struct buf *buffer)
{
  struct bucket *bucket = &bcache.buckets[buffer->blockno % NBUCKET];
  acquire(&bucket->lock);
  buffer->refcnt++;
  release(&bucket->lock);
}

void
bunpin(struct buf *buffer)
{
  struct bucket *bucket = &bcache.buckets[buffer->blockno % NBUCKET];
  acquire(&bucket->lock);
  buffer->refcnt--;
  release(&bucket->lock);
}
