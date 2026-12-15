//
// network system calls.
//

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "net.h"

struct sock {
  struct sock *next; // the next socket in the list
  uint32 raddr;      // the remote IPv4 address
  uint16 lport;      // the local UDP port number
  uint16 rport;      // the remote UDP port number
  struct spinlock lock; // protects the rxq
  struct mbufq rxq;  // a queue of packets waiting to be received
};

static struct spinlock lock;
static struct sock *sockets;

void
sockinit(void)
{
  initlock(&lock, "socktbl");
}

int
sockalloc(struct file **f, uint32 raddr, uint16 lport, uint16 rport)
{
  struct sock *si, *pos;

  si = 0;
  *f = 0;
  if ((*f = filealloc()) == 0)
    goto bad;
  if ((si = (struct sock*)kalloc()) == 0)
    goto bad;

  // initialize objects
  si->raddr = raddr;
  si->lport = lport;
  si->rport = rport;
  initlock(&si->lock, "sock");
  mbufq_init(&si->rxq);
  (*f)->type = FD_SOCK;
  (*f)->readable = 1;
  (*f)->writable = 1;
  (*f)->sock = si;

  // add to list of sockets
  acquire(&lock);
  pos = sockets;
  while (pos) {
    if (pos->raddr == raddr &&
        pos->lport == lport &&
	pos->rport == rport) {
      release(&lock);
      goto bad;
    }
    pos = pos->next;
  }
  si->next = sockets;
  sockets = si;
  release(&lock);
  return 0;

bad:
  if (si)
    kfree((char*)si);
  if (*f){
    (*f)->type = FD_NONE;
    fileclose(*f);
    *f = 0;
  }
  return -1;
}

void
sockclose(struct sock *socket)
{
  acquire(&lock);
  struct sock **link = &sockets;
  while(*link && *link != socket)
    link = &(*link)->next;
  if(*link)
    *link = socket->next;
  release(&lock);

  struct mbuf *packet;
  while((packet = mbufq_pophead(&socket->rxq)) != 0)
    mbuffree(packet);
  kfree(socket);
}

int
sockread(struct sock *socket, uint64 addr, int length)
{
  if(length < 0)
    return -1;
  if(length == 0)
    return 0;

  acquire(&socket->lock);
  while(mbufq_empty(&socket->rxq)){
    if(myproc()->killed){
      release(&socket->lock);
      return -1;
    }
    sleep(&socket->rxq, &socket->lock);
  }
  struct mbuf *packet = mbufq_pophead(&socket->rxq);
  release(&socket->lock);

  if(length > packet->len)
    length = packet->len;
  int result = copyout(myproc()->pagetable, addr, packet->head, length);
  mbuffree(packet);
  return result < 0 ? -1 : length;
}

int
sockwrite(struct sock *socket, uint64 addr, int length)
{
  if(length < 0 || length > MBUF_SIZE - MBUF_DEFAULT_HEADROOM)
    return -1;

  struct mbuf *packet = mbufalloc(MBUF_DEFAULT_HEADROOM);
  if(packet == 0)
    return -1;
  if(copyin(myproc()->pagetable, packet->head, addr, length) < 0){
    mbuffree(packet);
    return -1;
  }
  packet->len = length;
  net_tx_udp(packet, socket->raddr, socket->lport, socket->rport);
  return length;
}

// called by protocol handler layer to deliver UDP packets
void
sockrecvudp(struct mbuf *packet, uint32 raddr, uint16 lport, uint16 rport)
{
  acquire(&lock);
  for(struct sock *socket = sockets; socket; socket = socket->next){
    if(socket->raddr == raddr && socket->lport == lport &&
       socket->rport == rport){
      acquire(&socket->lock);
      mbufq_pushtail(&socket->rxq, packet);
      wakeup(&socket->rxq);
      release(&socket->lock);
      release(&lock);
      return;
    }
  }
  release(&lock);
  mbuffree(packet);
}
