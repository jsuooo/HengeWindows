/* SPDX-License-Identifier: GPL-2.0-or-later */
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../../devices/virtio_gpu.h"

int henge_windows_gpu_open(WinGpuBackend*backend,const char*frameworks,char*error,size_t capacity){
    @autoreleasepool {return win_gpu_backend_open(backend,frameworks,error,capacity);}
}
void henge_windows_gpu_poll(HvVirtioGpu*gpu){@autoreleasepool {hv_virtio_gpu_poll(gpu);}}
void henge_windows_gpu_destroy(HvVirtioGpu*gpu){@autoreleasepool {hv_virtio_gpu_destroy(gpu);}}

void *henge_gpu_texture_from_fd(int fd,uint32_t w,uint32_t h,uint32_t format,uint32_t stride,uint32_t offset){
    @autoreleasepool {
        struct stat st;
        if(fd<0||fstat(fd,&st)||st.st_size<=0){if(fd>=0)close(fd);return NULL;}
        uint64_t size=(uint64_t)st.st_size;
        if(!w||!h||w>4096||h>4096||(format!=1&&format!=2&&format!=67&&format!=68)||
           stride<(uint64_t)w*4||offset>size||(uint64_t)stride*h>size-offset||size>SIZE_MAX){close(fd);return NULL;}
        id<MTLDevice>device=MTLCreateSystemDefaultDevice();
        MTLPixelFormat pixel=(format==1||format==2)?MTLPixelFormatBGRA8Unorm:MTLPixelFormatRGBA8Unorm;
        NSUInteger alignment=[device minimumLinearTextureAlignmentForPixelFormat:pixel];
        if(!device||!alignment||stride%alignment||offset%alignment){close(fd);return NULL;}
        size_t page=(size_t)getpagesize();
        if(size>SIZE_MAX-(page-1)){close(fd);return NULL;}
        size_t mapped=((size_t)size+page-1)&~(page-1);
        void*bytes=mmap(NULL,mapped,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);close(fd);
        if(bytes==MAP_FAILED)return NULL;
        id<MTLBuffer>buffer=[device newBufferWithBytesNoCopy:bytes length:mapped options:MTLResourceStorageModeShared
            deallocator:^(void*pointer,NSUInteger length){munmap(pointer,length);}];
        if(!buffer){munmap(bytes,mapped);return NULL;}
        MTLTextureDescriptor*desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixel width:w height:h mipmapped:NO];
        desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
        id<MTLTexture>texture=[buffer newTextureWithDescriptor:desc offset:offset bytesPerRow:stride];
        return texture?(__bridge_retained void*)texture:NULL;
    }
}
void henge_gpu_texture_release(void*texture){if(texture)CFRelease(texture);}
