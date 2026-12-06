"""Compile the actual production wait function with deterministic kernel API stubs."""
import os
from pathlib import Path
import subprocess
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / 'cdl5-dma-proxy.c'


def test_wait_timeout_preserves_descriptor_and_partial_bytes():
    source = SOURCE.read_text(encoding='utf-8')
    function = source[source.index('static int cdl5_dma_wait('):source.index('static int cdl5_dma_open(')]
    # Baseline signature has no preserve flag; still execute it to reproduce abort.
    preserve_arg = ', true' if 'bool preserve' in function.split('{', 1)[0] else ''
    code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
typedef uint32_t u32;
struct mutex { int unused; }; struct completion { int completed; };
struct cdl5_dma_ioc { u32 length,timeout_ms; int status; u32 transferred; };
struct cdl5_dma_proxy { struct mutex lock; struct completion done; void *rx_chan; bool in_flight; u32 request_len,last_len; int status; };
static int terminated, simulate_done;
#define msecs_to_jiffies(x) (x)
#define mutex_lock(x) ((void)(x))
#define mutex_unlock(x) ((void)(x))
static long wait_for_completion_timeout(struct completion *c,unsigned long t) { (void)c; (void)t; return simulate_done; }
#define try_wait_for_completion(c) (simulate_done)
static void dmaengine_terminate_sync(void *c) { (void)c; terminated++; }
'''+function+r'''
int main(void) {
 struct cdl5_dma_proxy p={0}; struct cdl5_dma_ioc r={0};
 p.in_flight=true; p.request_len=4096; p.status=-EINPROGRESS; r.timeout_ms=100;
 for(int i=0;i<45;i++) {
   int result=cdl5_dma_wait(&p,&r PRESERVE);
   assert(terminated==0); assert(p.in_flight); assert(p.request_len==4096);
   assert(result==-EAGAIN); assert(r.transferred==0);
 }
 simulate_done=1; p.status=0; p.last_len=4096;
 assert(cdl5_dma_wait(&p,&r PRESERVE)==0);
 assert(!p.in_flight && r.transferred==4096 && terminated==0);
 simulate_done=0; p.in_flight=true; p.status=-EINPROGRESS;
 assert(cdl5_dma_wait(&p,&r LEGACY)==-ETIMEDOUT);
 assert(terminated==1 && !p.in_flight);
 return 0;
}
'''
    code = code.replace(' PRESERVE',preserve_arg).replace(' LEGACY',', false' if preserve_arg else '')
    gcc = os.environ.get('CC',r'C:\Strawberry\c\bin\gcc.exe' if os.name=='nt' else 'gcc')
    with tempfile.TemporaryDirectory(prefix='cdl_dma_wait_') as folder:
        c = Path(folder)/'wait.c'; exe=Path(folder)/'wait.exe'
        c.write_text(code,encoding='utf-8')
        subprocess.run([gcc,'-std=c11','-Wall','-Wextra','-Werror',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
