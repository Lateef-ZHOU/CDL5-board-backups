"""Exercise production START at both frame sizes, 4 MiB, and overflow."""
from pathlib import Path
import subprocess

def test_request_size_and_clear_range(tmp_path):
    source=(Path(__file__).resolve().parents[1]/'cdl5-dma-proxy.c').read_text()
    function=source[source.index('static int cdl5_dma_start('):source.index('static int cdl5_dma_wait(')]
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
typedef uint32_t u32;
typedef int dma_cookie_t;
struct dma_async_tx_descriptor {void (*callback)(void*);void *callback_param;};
struct cdl5_dma_ioc {u32 length,timeout_ms;int status;u32 transferred;};
struct cdl5_dma_proxy {void *rx_chan,*buf;uintptr_t dma_handle;int lock,done;u32 buf_size,request_len,last_len;bool in_flight;int status;};
#define mutex_lock(x) ((void)(x))
#define mutex_unlock(x) ((void)(x))
#define reinit_completion(x) ((void)(x))
#define DMA_DEV_TO_MEM 1
#define DMA_PREP_INTERRUPT 2
#define DMA_CTRL_ACK 4
static u32 submitted;
static struct dma_async_tx_descriptor descriptor;
static void cdl5_dma_complete(void *x) {(void)x;}
static struct dma_async_tx_descriptor *dmaengine_prep_slave_single(void *c,uintptr_t a,u32 n,int d,int f) {(void)c;(void)a;(void)d;(void)f;submitted=n;return &descriptor;}
#define dmaengine_submit(d) 1
#define dma_submit_error(c) ((void)(c),0)
#define dma_async_issue_pending(c) ((void)(c))
'''+function+r'''
int main(void) {
 struct cdl5_dma_proxy p={0};struct cdl5_dma_ioc r={0};
 const u32 sizes[]={1843232,2048032,4194304};
 p.buf_size=4194304;p.buf=malloc(p.buf_size+32);assert(p.buf);
 for(unsigned i=0;i<3;i++) {
  memset(p.buf,0x5a,p.buf_size+32);p.in_flight=false;r.length=sizes[i];
  assert(cdl5_dma_start(&p,&r)==0);assert(submitted==sizes[i]&&p.request_len==sizes[i]);
  assert(((unsigned char*)p.buf)[sizes[i]-1]==0);
  assert(((unsigned char*)p.buf)[sizes[i]]==0x5a);
 }
 p.in_flight=false;submitted=0;r.length=4194305;
 assert(cdl5_dma_start(&p,&r)==-EINVAL && submitted==0);
 free(p.buf);return 0;
}
'''
    c=tmp_path/'capacity.c';exe=tmp_path/'capacity.exe';c.write_text(code)
    subprocess.run([r'C:\Strawberry\c\bin\gcc.exe','-std=c11','-Wall','-Wextra','-Werror',str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
