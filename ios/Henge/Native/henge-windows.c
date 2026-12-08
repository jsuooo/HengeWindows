/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "henge-windows.h"
#include "henge-ios-jit.h"
#include "../../../windows/virt_platform.h"
#include "../../../windows/fw_cfg.h"
#include "dispatch.h"
#include "sysreg.h"
#include "gicv3.h"
#include "pl011.h"
#include "pl031.h"
#include "timer.h"
#include "pcie.h"
#include "virtio_blk.h"
#include "vm.h"
#include <pthread.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern HengeDualMapping *henge_ios_jit_get_mapping(void);
typedef struct {
    HvMachine m;
    HvCpu cpu;
    HvGic *gic;
    HvPl011 *uart;
    HvPl031 *rtc;
    HvPcie *pcie;
    HvVirtioBlk *blk, *target_blk;
    HvDisk disk, target_disk;
    WinFwCfg fw;
    void *flash,*ram;
    uint64_t ram_size;
    int machine_attempted;
    atomic_int done;
} Board;
static Board *active;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER, log_lock=PTHREAD_MUTEX_INITIALIZER;
static int state;
static char log_text[65536];
static size_t log_len;

static void append(const char *s,size_t n){
    pthread_mutex_lock(&log_lock);
    if(n>=sizeof log_text){s+=n-(sizeof log_text-1);n=sizeof log_text-1;}
    if(log_len+n>=sizeof log_text){
        size_t remove=log_len+n-(sizeof log_text-1);
        memmove(log_text,log_text+remove,log_len-remove);log_len-=remove;
    }
    memcpy(log_text+log_len,s,n);log_len+=n;log_text[log_len]=0;
    pthread_mutex_unlock(&log_lock);
}
static void message(const char *s){append(s,strlen(s));}
static void uart_out(void *opaque,uint8_t c){
    (void)opaque;char v=(c==10||c==13||c==9||(c>=32&&c<127))?(char)c:'.';append(&v,1);
}
static uint64_t tick(HvMachine *m,HvCpu *c){
    Board *b=m->tick_opaque;
    hv_dev_lock(m);
    uint64_t deadline=hv_timer_update(b->gic,c);
    hv_pl031_tick(b->rtc);
    hv_virtio_blk_poll(b->blk);
    hv_virtio_blk_poll(b->target_blk);
    hv_dev_unlock(m);
    return deadline;
}
static void destroy(Board *b){
    if(!b)return;
    hv_virtio_blk_destroy(b->blk);
    hv_virtio_blk_destroy(b->target_blk);
    if(b->target_disk.fd>=0){hv_disk_flush(&b->target_disk);hv_disk_close(&b->target_disk);}
    if(b->disk.fd>=0){hv_disk_flush(&b->disk);hv_disk_close(&b->disk);}
    if(b->machine_attempted)hv_machine_free(&b->m);
    if(b->gic){pthread_mutex_destroy(&b->gic->mu);free(b->gic);}
    free(b->uart);free(b->rtc);free(b->pcie);
    if(b->flash && b->flash!=MAP_FAILED)munmap(b->flash,WIN_FLASH_SIZE);
    if(b->ram && b->ram!=MAP_FAILED)munmap(b->ram,b->ram_size);
    free(b);
}
static void *kick(void *context){
    Board *b=context;
    while(!atomic_load(&b->done)){usleep(1000);hv_cpu_kick(&b->cpu);}
    return NULL;
}
static void *run(void *context){
    Board *b=context;
    hv_vm_cpu_qos();
    pthread_t ticker;
    int started=pthread_create(&ticker,NULL,kick,b)==0;
    int reason=started ? hv_run(&b->cpu) : -1;
    atomic_store(&b->done,1);
    if(started)pthread_join(ticker,NULL);
    char msg[200];
    snprintf(msg,sizeof msg,"\n[CPU exit=%d halt=%d PC=0x%llx]\n",reason,b->cpu.halted,(unsigned long long)b->cpu.pc);
    message(msg);
    pthread_mutex_lock(&lock);
    destroy(b);active=NULL;state=2;
    pthread_mutex_unlock(&lock);
    return NULL;
}
static int load_firmware(Board *b,const char *path){
    if(!path || !*path)return win_build_probe(b->flash,WIN_FLASH_SIZE)?0:-1;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if(fd<0)return -1;
    struct stat st;int ok=-1;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<4 || (uint64_t)st.st_size>WIN_FLASH_SIZE)goto end;
    size_t n=(size_t)st.st_size, off=0;
    while(off<n){ssize_t r=read(fd,(char*)b->flash+off,n-off);if(r<=0)goto end;off+=(size_t)r;}
    ok=win_firmware_valid(b->flash,n,n)?0:-1;
end:
    close(fd);return ok;
}
static int raw_disk_open(HvDisk *d,const char *path,int readonly){
    if(hv_disk_open(d,path,0,readonly))return -1;
    struct stat st; unsigned char prefix[4];
    if(fstat(d->fd,&st) || !S_ISREG(st.st_mode) || d->size<512 || d->size%512 ||
       hv_disk_read(d,0,prefix,sizeof prefix) || !memcmp(prefix,"vhdx",4) || !memcmp(prefix,"QFI\xfb",4))return -1;
    return 0;
}
int henge_windows_start(const char *firmware,const char *disk,const char *target,unsigned ram_mb,char *err,size_t cap){
    pthread_mutex_lock(&lock);
    if(active){if(err&&cap)snprintf(err,cap,"A firmware session is already running.");pthread_mutex_unlock(&lock);return -1;}
    const char *why="Not enough memory for the board.";
    Board *b=NULL;
    HengeDualMapping *jit=henge_ios_jit_get_mapping();
    if(!jit || !jit->rw_addr || !jit->rx_addr){why="Turn on JIT using Henge's debugger setup first.";goto fail;}
    if(ram_mb<128 || ram_mb>4096 || ram_mb%128){why="Choose 128–4096 MiB RAM, in multiples of 128.";goto fail;}
    /* Leave headroom for translation records, JIT and host app. */
    if((uint64_t)ram_mb*1048576+(512ull<<20)>henge_ios_available_memory()){why="Not enough available iPad memory. Select less guest RAM.";goto fail;}
    b=calloc(1,sizeof *b);
    if(!b)goto fail;
    b->disk.fd=b->disk.wfd=b->target_disk.fd=b->target_disk.wfd=-1;
    b->ram_size=(uint64_t)ram_mb<<20;
    b->flash=mmap(NULL,WIN_FLASH_SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    b->ram=mmap(NULL,(size_t)b->ram_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    if(b->flash==MAP_FAILED||b->ram==MAP_FAILED)goto fail;
    if(load_firmware(b,firmware)){why="Select a raw ARM64 firmware image (4 bytes–64 MiB); ISO, VHDX, PE and QCOW2 are not firmware.";goto fail;}
    if(!win_build_fdt(b->ram,WIN_FDT_CAP,b->ram_size)){why="Could not build the guest device tree.";goto fail;}
    b->machine_attempted=1;
    size_t jit_size=jit->size;
    if(jit_size>(256u<<20))jit_size=256u<<20; /* initial bring-up keeps overhead modest */
    if(hv_machine_init_jit(&b->m,jit->rx_addr,jit->rw_addr,jit_size))goto fail;
    if(hv_machine_add_ram(&b->m,WIN_FLASH_BASE,WIN_FLASH_SIZE,b->flash,1) ||
       hv_machine_add_ram(&b->m,WIN_RAM_BASE,b->ram_size,b->ram,0))goto fail;
    b->m.cntvoff=hv_counter();
    hv_cpu_reset(&b->cpu,&b->m);
    b->cpu.mpidr=0x80000000;
    b->cpu.pc=WIN_FLASH_BASE;
    b->cpu.x[0]=WIN_RAM_BASE;
    b->gic=hv_gicv3_create(&b->m,WIN_GICD,WIN_GICR);
    b->uart=hv_pl011_create(&b->m,b->gic,WIN_UART,WIN_UART_IRQ);
    b->rtc=hv_pl031_create(&b->m,b->gic,WIN_RTC,WIN_RTC_IRQ);
    b->pcie=hv_pcie_create(&b->m,b->gic,WIN_PCI_ECAM,WIN_PCI_ECAM_SIZE,WIN_PCI_MMIO,WIN_PCI_MMIO_SIZE,WIN_PCI_IRQ);
    b->uart->output=uart_out;
    b->fw.ram_bytes=b->ram_size;
    if(hv_machine_add_mmio(&b->m,WIN_FWCFG,0x18,&b->fw,win_fwcfg_read,win_fwcfg_write,"fw_cfg"))goto fail;
    if(disk && *disk){
        if(raw_disk_open(&b->disk,disk,1)){why="Cannot open the raw read-only disk (must be sector-aligned).";goto fail;}
        b->blk=hv_virtio_blk_create(&b->m,b->pcie,&b->disk,HV_VBLK_PLAIN);
        if(!b->blk){why="Could not create the virtio disk.";goto fail;}
    }
    if(target && *target){
        if(raw_disk_open(&b->target_disk,target,0)){why="Cannot open the private raw system disk.";goto fail;}
        b->target_blk=hv_virtio_blk_create(&b->m,b->pcie,&b->target_disk,HV_VBLK_PLAIN);
        if(!b->target_blk){why="Could not create the system disk controller.";goto fail;}
    }
    b->m.tick=tick;b->m.tick_opaque=b;b->m.log=1;
    pthread_mutex_lock(&log_lock);log_len=0;log_text[0]=0;pthread_mutex_unlock(&log_lock);
    message("[Experimental ARM64 board; not a Windows-capable VM yet]\n");
    active=b;state=1;
    pthread_t thread;
    if(pthread_create(&thread,NULL,run,b)){active=NULL;state=0;why="Cannot start guest CPU.";goto fail;}
    pthread_detach(thread);
    pthread_mutex_unlock(&lock);return 0;
fail:
    if(err&&cap)snprintf(err,cap,"%s",why);
    destroy(b);pthread_mutex_unlock(&lock);return -1;
}
void henge_windows_stop(void){
    pthread_mutex_lock(&lock);
    if(active){state=3;hv_machine_halt(&active->m,HV_HALT_HOST);}
    pthread_mutex_unlock(&lock);
}
size_t henge_windows_serial_input(const char *data,size_t length){
    size_t n=0;
    if(!data)return 0;
    pthread_mutex_lock(&lock);
    if(active && state==1){
        hv_dev_lock(&active->m);
        while(n<length && hv_pl011_receive(active->uart,(uint8_t)data[n]))n++;
        hv_dev_unlock(&active->m);
        hv_cpu_wake(&active->cpu);
    }
    pthread_mutex_unlock(&lock);
    return n;
}
int henge_windows_state(void){pthread_mutex_lock(&lock);int s=state;pthread_mutex_unlock(&lock);return s;}
size_t henge_windows_log(char *out,size_t capacity){
    if(!out||!capacity)return 0;
    pthread_mutex_lock(&log_lock);
    size_t n=log_len<capacity-1?log_len:capacity-1;
    memcpy(out,log_text+log_len-n,n);out[n]=0;
    pthread_mutex_unlock(&log_lock);return n;
}
