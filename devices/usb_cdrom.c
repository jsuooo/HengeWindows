// SPDX-License-Identifier: GPL-2.0-or-later
#include "usb_cdrom.h"
#include <string.h>
enum { CBW, DATA, CSW, DISCARD };
static uint32_t le32(const uint8_t*p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint32_t be32(const uint8_t*p){return (uint32_t)p[3]|(uint32_t)p[2]<<8|(uint32_t)p[1]<<16|(uint32_t)p[0]<<24;}
static unsigned be16(const uint8_t*p){return (unsigned)p[0]<<8|p[1];}
static void putbe(uint8_t*p,uint32_t v){for(int i=3;i>=0;i--){p[i]=v;v>>=8;}}
static void putle(uint8_t*p,uint32_t v){for(int i=0;i<4;i++){p[i]=v;v>>=8;}}
void hv_cdrom_reset(HvUsbCdrom*c){HvDisk*d=c->disk;memset(c,0,sizeof *c);c->disk=d;}
static void fail(HvUsbCdrom*c,int sense,int asc){c->status=1;c->sense=sense;c->asc=asc;}
static void command(HvUsbCdrom*c){
    const uint8_t*s=c->cbw+15;uint8_t*r=c->reply;unsigned len=0;
    uint64_t blocks=c->disk->size/2048;
    c->tag=le32(c->cbw+4);c->residue=le32(c->cbw+8);c->left=c->pos=c->from_disk=c->status=0;
    memset(r,0,sizeof c->reply);
    switch(s[0]){
    case 0x00:case 0x1b:case 0x1e:case 0x2f:case 0x35:break;
    case 0x03:r[0]=0x70;r[2]=c->sense;r[7]=10;r[12]=c->asc;c->sense=c->asc=0;len=s[4]<18?s[4]:18;break;
    case 0x12:
        if(s[1]&1){if(s[2]==0){r[0]=5;r[3]=3;r[4]=0;r[5]=0x80;r[6]=0x83;len=7;}
            else if(s[2]==0x80){r[0]=5;r[1]=0x80;r[3]=1;r[4]='1';len=5;}
            else {fail(c,5,0x24);break;}}
        else{r[0]=5;r[1]=0x80;r[2]=5;r[3]=2;r[4]=31;memcpy(r+8,"HENGE   USB DVD-ROM     1.0 ",28);len=36;}
        if(len>s[4])len=s[4];
        break;
    case 0x25:putbe(r,(uint32_t)(blocks-1));putbe(r+4,2048);len=8;break;
    case 0x28:case 0xa8:{
        uint64_t lba=be32(s+2),n=s[0]==0x28?be16(s+7):be32(s+6);
        if(lba>blocks||n>blocks-lba||n>UINT32_MAX/2048){fail(c,5,0x21);break;}
        c->offset=lba*2048;c->from_disk=1;len=(uint32_t)(n*2048);break;}
    case 0x43: // Single data track, lead-out
        r[1]=18;r[2]=r[3]=1;r[5]=0x14;r[6]=1;r[13]=0x14;r[14]=0xaa;
        if(s[1]&2){uint64_t a=blocks+150;r[10]=2;r[17]=(uint8_t)(a/4500);r[18]=(a/75)%60;r[19]=a%75;}
        else putbe(r+16,(uint32_t)blocks);
        len=be16(s+7)<20?be16(s+7):20;break;
    case 0x46: // current DVD-ROM profile, profile list and core feature
        r[3]=24;r[7]=0x10;r[10]=3;r[11]=4;r[13]=0x10;r[14]=1;
        r[17]=1;r[18]=3;r[19]=8;r[23]=2;r[24]=1;len=be16(s+7)<28?be16(s+7):28;break;
    case 0x1a:r[0]=3;r[2]=0x80;len=s[4]<4?s[4]:4;break;
    case 0x5a:r[1]=6;r[3]=0x80;len=be16(s+7)<8?be16(s+7):8;break;
    case 0x23:r[3]=8;putbe(r+4,(uint32_t)blocks);r[8]=2;r[10]=8;len=be16(s+7)<12?be16(s+7):12;break;
    case 0x51:r[1]=32;r[2]=0x0e;r[3]=1;r[4]=1;r[5]=1;r[6]=1;len=be16(s+7)<34?be16(s+7):34;break;
    default:fail(c,5,0x20);break;
    }
    if(c->residue&&!(c->cbw[12]&0x80)){fail(c,7,0x27);c->left=c->residue;c->phase=DISCARD;return;}
    c->left=len<c->residue?len:c->residue;
    c->phase=(c->left||c->residue)?DATA:CSW;
}
int hv_cdrom_out(HvUsbCdrom*c,const void*p,unsigned n){
    if(c->phase==DISCARD){unsigned k=n<c->left?n:c->left;c->left-=k;if(!c->left)c->phase=CSW;return (int)k;}
    if(c->phase!=CBW||n>31-c->cbw_len)return -1;
    memcpy(c->cbw+c->cbw_len,p,n);c->cbw_len+=n;
    if(c->cbw_len==31){if(le32(c->cbw)!=0x43425355||c->cbw[13]||!c->cbw[14]||c->cbw[14]>16)return -1;command(c);}
    return (int)n;
}
int hv_cdrom_in(HvUsbCdrom*c,void*p,unsigned n){
    if(c->phase==DATA){
        unsigned k=n<c->left?n:c->left;
        if(k&&c->from_disk){if(hv_disk_read(c->disk,c->offset+c->pos,p,k)){fail(c,3,0x11);c->left=0;c->phase=CSW;return 0;}}
        else if(k)memcpy(p,c->reply+c->pos,k);
        c->left-=k;c->residue-=k;c->pos+=k;if(!c->left){c->phase=CSW;c->pos=0;}return (int)k;
    }
    if(c->phase==CSW){
        uint8_t csw[13];putle(csw,0x53425355);putle(csw+4,c->tag);putle(csw+8,c->residue);csw[12]=c->status;
        // A command without a data response may receive an IN data TD first.
        unsigned k=n<13-c->pos?n:13-c->pos;memcpy(p,csw+c->pos,k);c->pos+=k;
        if(c->pos==13){c->phase=CBW;c->cbw_len=c->pos=0;}return (int)k;
    }
    return -1;
}
