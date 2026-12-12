// SPDX-License-Identifier: GPL-2.0-or-later
// Boot real ArmVirtQemu firmware with the same board used by the iPad app.
// No Windows distribution or fake installer is used here.
#include "../ios/Henge/Native/henge-windows.h"
#include "../windows/ram_backing.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
static void snapshot(const char*path){
    uint32_t w,h,fourcc;
    uint8_t*p=henge_windows_frame_copy(&w,&h,&fourcc);
    if(!p)return;
    FILE*f=fopen(path,"wb");
    if(f){
        fprintf(f,"P6\n%u %u\n255\n",w,h);
        for(uint64_t pixel=0;pixel<(uint64_t)w*h;pixel++){
            uint8_t*b=p+pixel*4;
            uint8_t rgb[]={b[fourcc==WIN_RAMFB_XRGB?2:0],b[1],b[fourcc==WIN_RAMFB_XRGB?0:2]};
            fwrite(rgb,1,3,f);
        }
        fclose(f);
    }
    henge_windows_free_frame(p);
}
int main(int argc,char**argv){
    if(argc<3||argc>6)return 2;
    unsigned cpus=argc>=4?(unsigned)atoi(argv[3]):1;
    const char*tpm=argc>=5?argv[4]:"";
    int ram_mode=argc>=6?atoi(argv[5]):WIN_RAM_PHYSICAL;
    if(ram_mode<WIN_RAM_AUTO||ram_mode>WIN_RAM_FILE)return 2;
    int test_input=getenv("HENGE_TEST_UEFI_INPUT")!=NULL;
    alarm(test_input?360:100);
    char err[512]={0},log[65536];
    if(henge_windows_start(argv[1],"","","/tmp","",argv[2],test_input?4096:512,ram_mode,cpus,tpm,err,sizeof err)){
        fprintf(stderr,"UEFI board start failed: %s\n",err);return 1;
    }
    int gop=0;
    for(unsigned i=0;i<60&&henge_windows_state()==1;i++){
        WinRamfb frame;
        if(henge_windows_frame_info(&frame)){
            size_t row=((size_t)frame.width*4+255)&~(size_t)255;
            size_t bytes=row*frame.height;
            uint8_t*p=malloc(bytes);
            if(!p)return 1;
            int copied=henge_windows_frame_blit(&frame,p,bytes,row);
            WinRamfb changed=frame;changed.width++;
            if(henge_windows_frame_blit(&changed,p,bytes,row)){free(p);return 1;}
            free(p);
            if(copied){printf("UEFI configured GOP with shared-buffer capture: %ux%u\n",frame.width,frame.height);gop=1;break;}
        }
        sleep(1);
    }
    int input_ok=!test_input;
    if(test_input && gop){
        int menu=0,entered=0;
        for(unsigned i=0;i<240 && henge_windows_state()==1;i++){
            henge_windows_log(log,sizeof log);
            if(strstr(log,"Select Language")){menu=1;break;}
            if(!entered && strstr(log,"Press any key")){
                henge_windows_serial_input("\r",1);entered=1;
            }
            if(i && i%20==0){
                uint64_t info[4];henge_windows_test_input_info(info);
                fprintf(stderr,"UEFI input at %u seconds: configured %llu running %llu delivered %llu mouse %llu\n",i,
                    (unsigned long long)info[0],(unsigned long long)info[1],
                    (unsigned long long)info[2],(unsigned long long)info[3]);
                snapshot("uefi-before.ppm");
                henge_windows_key(0x28,1);usleep(100000);henge_windows_key(0x28,0);
                henge_windows_serial_input("\r",1);
            }
            sleep(1);
        }
        if(menu){
            henge_windows_key(0x4d,1); /* End selects Reset, without activating it. */
            usleep(100000);
            henge_windows_key(0x4d,0);
            for(unsigned i=0;i<20 && henge_windows_state()==1;i++){
                henge_windows_log(log,sizeof log);
                if(strstr(log,"Reset the current setting.")){input_ok=1;break;}
                sleep(1);
            }
        }
    }
    if(test_input)snapshot("uefi-after.ppm");
    henge_windows_memory_pressure();
    henge_windows_stop();
    for(unsigned i=0;i<20;i++){
        int state=henge_windows_state();
        if(state!=1&&state!=3&&state!=4)break;
        sleep(1);
    }
    int state=henge_windows_state();
    if(state==1||state==3||state==4){fprintf(stderr,"FAIL: guest/RAM worker did not stop\n");return 1;}
    henge_windows_log(log,sizeof log);puts(log);
    if(!gop){fprintf(stderr,"FAIL: real UEFI did not configure the framebuffer in 60 seconds; Windows boot remains unverified.\n");return 1;}
    if(!input_ok){fprintf(stderr,"FAIL: guest keyboard did not navigate the real UEFI menu.\n");return 1;}
    puts(test_input?"PASS: real ArmVirtQemu menu accepted the guest keyboard.":"PASS: real ArmVirtQemu initialized GOP (not a Windows installation test).");return 0;
}
