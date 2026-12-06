/* Run only in maintenance, service stopped and PL already STOPPED.
 * Does not access PL MMIO or change trigger configuration. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
struct request { uint32_t length,timeout_ms; int32_t status; uint32_t transferred; };
#define START _IOWR('q',1,struct request)
#define RESET _IO('q',3)
#define WAIT_KEEP _IOWR('q',4,struct request)
#define CAPS _IOR('q',5,uint32_t)
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(void){
 int fd=open("/dev/cdl5_dma_proxy",O_RDWR),second;uint32_t caps=0;double begin;
 struct request r={.length=4096,.timeout_ms=100};
 assert(fd>=0);assert(ioctl(fd,CAPS,&caps)==0 && (caps&1));
 second=open("/dev/cdl5_dma_proxy",O_RDWR);assert(second<0 && errno==EBUSY);
 assert(ioctl(fd,START,&r)==0);begin=now();
 for(int i=0;i<40;i++){
  assert(ioctl(fd,WAIT_KEEP,&r)<0 && errno==EAGAIN);
  assert(r.status==-EAGAIN && r.transferred==0);
  assert(ioctl(fd,START,&r)<0 && errno==EBUSY);
 }
 printf("WAIT_KEEP elapsed=%.3f seconds; same descriptor retained across 40 expiries\n",now()-begin);
 assert(ioctl(fd,RESET)==0);assert(ioctl(fd,START,&r)==0);
 assert(close(fd)==0);
 fd=open("/dev/cdl5_dma_proxy",O_RDWR);assert(fd>=0);
 assert(ioctl(fd,START,&r)==0);assert(ioctl(fd,RESET)==0);assert(close(fd)==0);
 puts("DMA_KEEP_PROBE_PASS cancel close reopen exclusive_open");return 0;
}
