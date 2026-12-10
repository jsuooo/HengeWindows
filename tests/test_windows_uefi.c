// SPDX-License-Identifier: GPL-2.0-or-later
// Boot real ArmVirtQemu firmware with the same board used by the iPad app.
// No Windows distribution or fake installer is used here.
#include "../ios/Henge/Native/henge-windows.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
int main(int argc,char**argv){
    if(argc<3||argc>5)return 2;
    unsigned cpus=argc>=4?(unsigned)atoi(argv[3]):1;
    const char*tpm=argc>=5?argv[4]:"";
    alarm(100);
    char err[512]={0},log[65536];
    if(henge_windows_start(argv[1],"","","/tmp","",argv[2],512,1,cpus,tpm,err,sizeof err)){
        fprintf(stderr,"UEFI board start failed: %s\n",err);return 1;
    }
    int gop=0;
    for(unsigned i=0;i<60&&henge_windows_state()==1;i++){
        uint32_t w=0,h=0,f=0;uint8_t*p=henge_windows_frame_copy(&w,&h,&f);
        if(p){henge_windows_free_frame(p);printf("UEFI configured GOP: %ux%u\n",w,h);gop=1;break;}
        sleep(1);
    }
    henge_windows_stop();
    for(unsigned i=0;i<20&&henge_windows_state()==3;i++)sleep(1);
    henge_windows_log(log,sizeof log);puts(log);
    if(!gop){fprintf(stderr,"FAIL: real UEFI did not configure the framebuffer in 60 seconds; Windows boot remains unverified.\n");return 1;}
    puts("PASS: real ArmVirtQemu initialized GOP (not a Windows installation test).");return 0;
}
