/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "henge-windows.h"
#include "henge-ios-jit.h"
#include "../../../windows/virt_platform.h"
#include "../../../windows/fw_cfg.h"
#include "../../../windows/ram_backing.h"
#include "../../../windows/acpi.h"
#include "../../../windows/pflash.h"
#include "../../../windows/tpm_backend.h"
#include "xhci.h"
#include "dispatch.h"
#include "sysreg.h"
#include "gicv3.h"
#include "pl011.h"
#include "pl031.h"
#include "timer.h"
#include "pcie.h"
#include "virtio_blk.h"
#include "nvme.h"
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
    HvCpu cpus[WIN_MAX_CPUS];
    unsigned ncpus;
    HvGic *gic;
    HvPl011 *uart;
    HvPl031 *rtc;
    HvPcie *pcie;
    HvXhci *usb;
    HvVirtioBlk *blk;
    HvNvme *nvme;
    HvDisk disk, target_disk;
    WinFwCfg fw;
    WinAcpi acpi;
    WinRam backing;
    WinPflash vars;
    WinTpm tpm;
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
    if(c->index==0){
        hv_pl031_tick(b->rtc);
        hv_virtio_blk_poll(b->blk);
        if(b->usb)hv_xhci_poll(b->usb);
    }
    hv_dev_unlock(m);
    return deadline;
}
static void destroy(Board *b){
    if(!b)return;
    hv_virtio_blk_destroy(b->blk);
    free(b->nvme);
    if(b->target_disk.fd>=0){hv_disk_flush(&b->target_disk);hv_disk_close(&b->target_disk);}
    if(b->disk.fd>=0){hv_disk_flush(&b->disk);hv_disk_close(&b->disk);}
    if(b->machine_attempted)hv_machine_free(&b->m);
    if(b->gic){pthread_mutex_destroy(&b->gic->mu);free(b->gic);}
    if(b->usb){pthread_mutex_destroy(&b->usb->mu);free(b->usb);}
    free(b->uart);free(b->rtc);free(b->pcie);
    win_tpm_close(&b->tpm);
    win_pflash_close(&b->vars);
    if(b->flash && b->flash!=MAP_FAILED)munmap(b->flash,WIN_FLASH_SIZE);
    win_ram_close(&b->backing);
    free(b);
}
static void *kick(void *context){
    Board *b=context;
    while(!atomic_load(&b->done)){usleep(1000);hv_machine_kick_all(&b->m);}
    return NULL;
}
static void *run_secondary(void *context){
    HvCpu*c=context;
#ifndef HENGE_WINDOWS_HOST_TEST
    hv_vm_cpu_qos();
#endif
    int reason=hv_run(c);
    if(!c->halted){
        char msg[128];snprintf(msg,sizeof msg,"[Secondary CPU %u exited unexpectedly: %d]\n",c->index,reason);message(msg);
        hv_machine_halt(c->m,HV_HALT_HOST);
    }
    return NULL;
}
static void *run(void *context){
    Board *b=context;
#ifndef HENGE_WINDOWS_HOST_TEST
    hv_vm_cpu_qos();
#endif
    pthread_t ticker,threads[WIN_MAX_CPUS];
    unsigned started_cpus=1;
    pthread_attr_t attr;pthread_attr_init(&attr);pthread_attr_setstacksize(&attr,8u<<20);
    for(unsigned i=1;i<b->ncpus;i++){
        if(pthread_create(&threads[i],&attr,run_secondary,&b->cpus[i]))break;
        started_cpus++;
    }
    pthread_attr_destroy(&attr);
    int started=started_cpus==b->ncpus && pthread_create(&ticker,NULL,kick,b)==0;
    if(!started)message("[Could not start all vCPU threads]\n");
    int reason=started ? hv_run(&b->cpus[0]) : -1;
    hv_machine_halt(&b->m,HV_HALT_HOST);
    atomic_store(&b->done,1);
    if(started)pthread_join(ticker,NULL);
    for(unsigned i=1;i<started_cpus;i++)pthread_join(threads[i],NULL);
    char msg[200];
    snprintf(msg,sizeof msg,"\n[CPU exit=%d halt=%d PC=0x%llx]\n",reason,b->cpus[0].halted,(unsigned long long)b->cpus[0].pc);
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
static int guest_read(void *opaque,uint64_t addr,void *dst,size_t size){
    Board*b=opaque;
    if(addr<WIN_RAM_BASE||addr-WIN_RAM_BASE>b->ram_size||size>b->ram_size-(addr-WIN_RAM_BASE))return -1;
    memcpy(dst,(uint8_t*)b->ram+(addr-WIN_RAM_BASE),size);return 0;
}
static int guest_write(void *opaque,uint64_t addr,const void *src,size_t size){
    Board*b=opaque;
    if(addr<WIN_RAM_BASE||addr-WIN_RAM_BASE>b->ram_size||size>b->ram_size-(addr-WIN_RAM_BASE))return -1;
    memcpy((uint8_t*)b->ram+(addr-WIN_RAM_BASE),src,size);
    hv_dma_written(&b->m,addr,size);return 0;
}
int henge_windows_start(const char *firmware,const char *disk,const char *target,const char *cache_dir,
                        const char *vars_path,const char *vars_template,unsigned ram_mb,int ram_mode,unsigned cpu_count,const char *tpm_path,char *err,size_t cap){
    pthread_mutex_lock(&lock);
    if(active){if(err&&cap)snprintf(err,cap,"A firmware session is already running.");pthread_mutex_unlock(&lock);return -1;}
    const char *why="Not enough memory for the board.";
    Board *b=NULL;
#ifndef HENGE_WINDOWS_HOST_TEST
    HengeDualMapping *jit=henge_ios_jit_get_mapping();
    if(!jit || !jit->rw_addr || !jit->rx_addr){why="Turn on JIT using Henge's debugger setup first.";goto fail;}
#endif
    char ram_error[512];
    if(ram_mb<128 || ram_mb>16384 || ram_mb%128){why="Choose 128–16384 MiB RAM, in multiples of 128.";goto fail;}
    if(!cpu_count||cpu_count>WIN_MAX_CPUS||cpu_count>HV_MAX_CPUS){why="Choose 1–8 vCPUs.";goto fail;}
    b=calloc(1,sizeof *b);
    if(!b)goto fail;
    b->disk.fd=b->disk.wfd=b->target_disk.fd=b->target_disk.wfd=b->backing.fd=b->vars.fd=b->tpm.fd=-1;
    b->ncpus=cpu_count;
    b->ram_size=(uint64_t)ram_mb<<20;
    b->flash=mmap(NULL,WIN_FLASH_SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    if(b->flash==MAP_FAILED)goto fail;
#ifdef HENGE_WINDOWS_HOST_TEST
    uint64_t available=8ull<<30;
#else
    uint64_t available=henge_ios_available_memory();
#endif
    if(win_ram_open(&b->backing,b->ram_size,available,ram_mode,cache_dir,ram_error,sizeof ram_error)){
        why=ram_error;goto fail;
    }
    b->ram=b->backing.data;
    /* Imported EDK2 needs a separate variable flash bank; the diagnostic uses
       volatile flash and does not touch the persistent variables. */
    if(win_pflash_open(&b->vars,firmware&&*firmware?vars_path:NULL,firmware&&*firmware?vars_template:NULL)){
        why="Cannot open/create UEFI variable flash.";goto fail;
    }
    if(load_firmware(b,firmware)){why="Select a raw ARM64 firmware image (4 bytes–64 MiB); ISO, VHDX, PE and QCOW2 are not firmware.";goto fail;}
    if(tpm_path&&*tpm_path && win_tpm_open(&b->tpm,tpm_path)){why="Cannot initialize TPM 2.0 persistent state. Existing state was not reset.";goto fail;}
    if(!win_build_fdt_config(b->ram,WIN_FDT_CAP,b->ram_size,cpu_count,tpm_path&&*tpm_path)){why="Could not build the guest device tree.";goto fail;}
    b->machine_attempted=1;
#ifdef HENGE_WINDOWS_HOST_TEST
    if(hv_machine_init(&b->m,64u<<20))goto fail;
#else
    size_t jit_size=jit->size;
    if(jit_size>(256u<<20))jit_size=256u<<20; /* initial bring-up keeps overhead modest */
    if(hv_machine_init_jit(&b->m,jit->rx_addr,jit->rw_addr,jit_size))goto fail;
#endif
    if(hv_machine_add_ram(&b->m,WIN_FLASH_BASE,WIN_FLASH_SIZE,b->flash,1) ||
       hv_machine_add_ram(&b->m,WIN_RAM_BASE,b->ram_size,b->ram,0))goto fail;
    b->m.cntvoff=hv_counter();
    for(unsigned i=0;i<cpu_count;i++){
        HvCpu*c=&b->cpus[i];hv_cpu_reset_index(c,&b->m,i);
        c->mpidr=0x80000000u|i;c->off=i!=0;
    }
    b->cpus[0].pc=WIN_FLASH_BASE;b->cpus[0].x[0]=WIN_RAM_BASE;
    b->gic=hv_gicv3_create(&b->m,WIN_GICD,WIN_GICR);
    b->uart=hv_pl011_create(&b->m,b->gic,WIN_UART,WIN_UART_IRQ);
    b->rtc=hv_pl031_create(&b->m,b->gic,WIN_RTC,WIN_RTC_IRQ);
    b->pcie=hv_pcie_create(&b->m,b->gic,WIN_PCI_ECAM,WIN_PCI_ECAM_SIZE,WIN_PCI_MMIO,WIN_PCI_MMIO_SIZE,WIN_PCI_IRQ);
    b->uart->output=uart_out;
    win_fwcfg_init(&b->fw,WIN_RAM_BASE,b->ram_size,b,guest_read,guest_write);
    b->fw.cpus=cpu_count;
    if(win_acpi_build_config(&b->acpi,cpu_count,tpm_path&&*tpm_path)||win_acpi_register(&b->acpi,&b->fw)){
        why="Cannot publish ACPI tables.";goto fail;
    }
    if(hv_machine_add_mmio(&b->m,WIN_VAR_BASE,WIN_VAR_SIZE,&b->vars,win_pflash_read,win_pflash_write,"UEFI-vars"))goto fail;
    if(b->tpm.initialized && hv_machine_add_mmio(&b->m,WIN_TPM_BASE,WIN_TPM_SIZE,&b->tpm.tis,win_tpm_tis_read,win_tpm_tis_write,"TPM2-TIS"))goto fail;
    if(hv_machine_add_mmio(&b->m,WIN_FWCFG,0x18,&b->fw,win_fwcfg_read,win_fwcfg_write,"fw_cfg"))goto fail;
    int iso_media=0;
    if(disk && *disk){
        if(raw_disk_open(&b->disk,disk,1)){why="Cannot open the raw read-only disk (must be sector-aligned).";goto fail;}
        unsigned char iso[5];
        for(uint64_t sector=16;sector<32;sector++){
            uint64_t offset=sector*2048+1;
            if(b->disk.size<offset+sizeof iso || hv_disk_read(&b->disk,offset,iso,sizeof iso))break;
            if(!memcmp(iso,"CD001",5)||!memcmp(iso,"BEA01",5)||!memcmp(iso,"NSR02",5)||!memcmp(iso,"NSR03",5)){
                iso_media=1;break;
            }
        }
        if(iso_media){
            if(b->disk.size%2048){why="ISO media must be aligned to 2048 bytes.";goto fail;}
        }else{
            b->blk=hv_virtio_blk_create(&b->m,b->pcie,&b->disk,HV_VBLK_PLAIN);
            if(!b->blk){why="Could not create the raw media controller.";goto fail;}
        }
    }
    if(target && *target){
        if(raw_disk_open(&b->target_disk,target,0)){why="Cannot open the private raw system disk.";goto fail;}
        b->nvme=hv_nvme_create(&b->m,b->pcie,&b->target_disk);
        if(!b->nvme){why="Could not create the system disk controller.";goto fail;}
    }
    b->usb=hv_xhci_create(&b->m,b->pcie);
    if(!b->usb){why="Cannot create USB controller.";goto fail;}
    b->usb->generic_mouse=1;
    if(iso_media)hv_xhci_attach_cdrom(b->usb,&b->disk);
    b->m.tick=tick;b->m.tick_opaque=b;b->m.log=1;
    pthread_mutex_lock(&log_lock);log_len=0;log_text[0]=0;pthread_mutex_unlock(&log_lock);
    message("[Experimental ARM64 UEFI / ACPI / RAM framebuffer board]\n");
    char ram_log[128];snprintf(ram_log,sizeof ram_log,"[Guest RAM: %u MiB; %s]\n",ram_mb,b->backing.file_backed?"disk-backed mapping (OS page cache)":"anonymous physical mapping");
    message(ram_log);
    snprintf(ram_log,sizeof ram_log,"[ARM64 vCPUs: %u, PSCI SMP]\n",cpu_count);message(ram_log);
    if(b->tpm.initialized)message("[TPM 2.0: libtpms software TPM, persistent private state]\n");
    if(iso_media)message("[Boot media: USB DVD-ROM (read-only)]\n");
    if(b->nvme)message("[System disk: PCIe NVMe]\n");
    active=b;state=1;
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr,8u<<20);
    pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED);
    int start_error=pthread_create(&thread,&attr,run,b);
    pthread_attr_destroy(&attr);
    if(start_error){active=NULL;state=0;why="Cannot start guest CPU.";goto fail;}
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
        hv_cpu_wake(&active->cpus[0]);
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

void henge_windows_key(uint8_t usage,int down){
    pthread_mutex_lock(&lock);if(active&&state==1)hv_xhci_key(active->usb,usage,down);pthread_mutex_unlock(&lock);
}
void henge_windows_mouse(int dx,int dy,unsigned buttons){
    if(dx>2048)dx=2048;
    if(dx< -2048)dx=-2048;
    if(dy>2048)dy=2048;
    if(dy< -2048)dy=-2048;
    pthread_mutex_lock(&lock);if(active&&state==1)hv_xhci_mouse(active->usb,dx,dy,buttons);pthread_mutex_unlock(&lock);
}
uint8_t *henge_windows_frame_copy(uint32_t*w,uint32_t*h,uint32_t*fourcc){
    uint8_t *copy=NULL;
    pthread_mutex_lock(&lock);
    if(active&&state==1&&w&&h&&fourcc){
        hv_dev_lock(&active->m);
        WinRamfb f=active->fw.frame;
        hv_dev_unlock(&active->m);
        if(f.width&&f.height){
            size_t row=(size_t)f.width*4;
            copy=malloc(row*f.height);
            if(copy){
                const uint8_t*src=(const uint8_t*)active->ram+(f.addr-WIN_RAM_BASE);
                for(uint32_t y=0;y<f.height;y++)memcpy(copy+y*row,src+(size_t)y*f.stride,row);
                *w=f.width;*h=f.height;*fourcc=f.fourcc;
            }
        }
    }
    pthread_mutex_unlock(&lock);return copy;
}
void henge_windows_free_frame(void*frame){free(frame);}
