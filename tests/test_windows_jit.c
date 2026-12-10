/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Run the Windows board diagnostic on Henge's real Apple-aarch64 JIT. */
#include "virt_platform.h"
#include "dispatch.h"
#include "exception.h"
#include "gicv3.h"
#include "pl011.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static HvMachine machine;
static HvCpu cpu, secondary;
static char logbuf[256];
static size_t log_len;
static void output(void *unused,uint8_t c){
    (void)unused;
    assert(log_len<sizeof logbuf-1);logbuf[log_len++]=(char)c;
}
static void*secondary_run(void*unused){(void)unused;hv_run(&secondary);return NULL;}
static void smp_test(void){
    uint32_t *code=aligned_alloc(16384,16384);
    uint64_t *ram=aligned_alloc(16384,16384);
    assert(code&&ram);memset(code,0,16384);memset(ram,0,16384);
    // CPU0 executes the PSCI CPU_ON call in the JIT, then waits for shutdown.
    const uint32_t primary[]={0x52800060,0x72b88000,0xd2800021,0xd2802002,0xd28acf03,0xf2a24683,0xd4000002,0x14000000};
    memcpy(code,primary,sizeof primary);
    const uint32_t entry[]={0xd2880001,0xf9000020,0x52800100,0x72b08000,0xd4000002};
    // CPU1 writes its PSCI context to guest RAM at 0x4000, then powers off the VM.
    memcpy(code+64,entry,sizeof entry);
    assert(hv_machine_init(&machine,8u<<20)==0);
    assert(!hv_machine_add_ram(&machine,0,16384,code,1));
    assert(!hv_machine_add_ram(&machine,0x4000,16384,ram,0));
    hv_cpu_reset_index(&cpu,&machine,0);hv_cpu_reset_index(&secondary,&machine,1);
    cpu.mpidr=0x80000000;secondary.mpidr=0x80000001;secondary.off=1;
    pthread_t thread;assert(!pthread_create(&thread,NULL,secondary_run,NULL));
    assert(hv_run(&cpu)==HV_EXIT_HALT);
    assert(cpu.x[0]==0&&cpu.halted==HV_HALT_SHUTDOWN);
    assert(!pthread_join(thread,NULL));assert(ram[0]==0x12345678);
    assert(secondary.halted==HV_HALT_SHUTDOWN);
    hv_machine_free(&machine);free(ram);free(code);
    puts("PASS: PSCI CPU_ON starts a second vCPU which executes real guest code");
}
int main(void){
    alarm(20);
    void *flash=aligned_alloc(16384,16384);assert(flash);
    memset(flash,0,16384);assert(win_build_probe(flash,16384));
    assert(hv_machine_init(&machine,8u<<20)==0);
    assert(hv_machine_add_ram(&machine,WIN_FLASH_BASE,16384,flash,1)==0);
    hv_cpu_reset(&cpu,&machine);cpu.pc=WIN_FLASH_BASE;
    // The same real HVC handler EDK2 uses during EFI RNG initialization.
    cpu.x[0]=0x80000000;assert(hv_exception_insn(&cpu,0xd4000002,0)==0);assert(cpu.x[0]==0x10001);
    cpu.x[0]=0x84000050;assert(hv_exception_insn(&cpu,0xd4000002,0)==0);assert(cpu.x[0]==0x10000);
    cpu.x[0]=0x84000051;cpu.x[1]=0xc4000053;assert(!hv_exception_insn(&cpu,0xd4000002,0)&&cpu.x[0]==0);
    cpu.x[0]=0x84000051;cpu.x[1]=0x84000052;assert(!hv_exception_insn(&cpu,0xd4000002,0)&&cpu.x[0]==0);
    cpu.x[0]=0x84000052;assert(!hv_exception_insn(&cpu,0xd4000002,0)&&cpu.x[0]==0x9b27de93);
    cpu.x[0]=0xc4000053;cpu.x[1]=7;assert(!hv_exception_insn(&cpu,0xd4000002,0)&&cpu.x[0]==0);
    assert(cpu.x[1]==0&&cpu.x[2]==0&&cpu.x[3]<128);
    cpu.x[0]=0xc4000053;cpu.x[1]=193;assert(!hv_exception_insn(&cpu,0xd4000002,0)&&cpu.x[0]==(uint64_t)-2);
    hv_cpu_reset(&cpu,&machine);cpu.pc=WIN_FLASH_BASE;
    HvGic *gic=hv_gicv3_create(&machine,WIN_GICD,WIN_GICR);
    HvPl011 *uart=hv_pl011_create(&machine,gic,WIN_UART,WIN_UART_IRQ);
    uart->output=output;
    assert(hv_run(&cpu)==HV_EXIT_HALT);
    assert(cpu.halted==HV_HALT_SHUTDOWN);
    assert(strstr(logbuf,"UART OK; PSCI shutdown"));
    hv_machine_free(&machine);
    pthread_mutex_destroy(&gic->mu);free(gic);free(uart);free(flash);
    puts("PASS: Henge JIT executed ARM64 diagnostic; UART output and PSCI shutdown verified");
    smp_test();
    return 0;
}
