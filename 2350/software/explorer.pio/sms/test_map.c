#include "input.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>

static uint8_t image[SMS_INPUT_COPY_SIZE+512], ram[40960], copy[SMS_INPUT_COPY_SIZE];
static sms_map cart;
static sms_analysis scratch;
static const uint8_t *source;
static uint32_t size;

static bool parse(uint32_t n) {
    source = image;
    size = n;
    return sms_image(&source,&size);
}

static void load(const char *path, unsigned n) {
    FILE *f = fopen(path,"rb");
    assert(f && fread(image,1,n,f)==n && fgetc(f)==EOF);
    fclose(f);
    assert(parse(n));
    assert(sms_checksum(source,size,0x7ff0)==(image[0x7ffa]|image[0x7ffb]<<8));
}

int main(void) {
    image[0x443]=0xdb;
    image[0x444]=0xdc;
    assert(sms_joystick(image,131072,copy,&scratch,SMS_SEGA)==image);
    assert(sms_title_length("Sonic.SmS")==5);
    assert(sms_title_length("Test.sms.2.sms")==10);
    assert(sms_title_length("Renamed")==7);
    for (unsigned n=8192;n<=32768;n*=2) {
        memset(image,0,sizeof(image));
        assert(parse(n));
        for (unsigned i=0;i<n;i++) image[i]=i>>8;
        sms_init(&cart,image,n,SMS_SEGA,ram);
        for (unsigned i=0;i<49152;i++) assert(sms_read(&cart,i)==image[i%n]);
        memset(image,0,sizeof(image));
        assert(!parse(n+512));
        uint8_t *h=image+512+n-16;
        memcpy(h,"TMR SEGA",8);
        h[15]=n==8192?0x4a:n==16384?0x4b:0x4c;
        assert(parse(n+512) && size==n && source==image+512);
        image[512]++;
        assert(!parse(n+512));
        assert(!parse(n-1));
    }
    load("build/sms/diagnostic.sms",32768);
    const uint8_t *joy = sms_joystick(image,size,copy,&scratch,SMS_SEGA);
    assert(joy==copy && joy[512]==0xcd && image[513]==0xdc);
    image[2000]++;
    // Different identity. The decoded BIT test permits only a port edit.
    assert(sms_joystick(image,size,copy,&scratch,SMS_SEGA)==copy);
    assert(copy[513]==0xa2);
    copy[513]=0xdc;
    assert(!memcmp(image,copy,size));
    image[0x7fff]=0x4e;
    assert(!parse(32768));
    load("build/sms/banks.sms",65536);
    sms_init(&cart,image,size,SMS_SEGA,ram);
    assert(sms_read(&cart,0)==0xf3 && sms_read(&cart,0x4000)==0xa1);
    sms_write(&cart,65535,3);
    assert(sms_read(&cart,0x8000)==0xa3 && sms_read(&cart,0xdfff)==3);
    sms_write(&cart,0xdfff,9);
    assert(sms_read(&cart,65535)==9 && sms_read(&cart,0x8000)==0xa3);
    sms_write(&cart,0xfffd,2);
    assert(sms_read(&cart,0)==0xf3 && sms_read(&cart,1024)==0xa2);
    sms_write(&cart,0xffee,72);
    assert(sms_read(&cart,0xdfee)==72);
    sms_write(&cart,0xdffc,8);
    assert(!cart.control);
    for (int v=8;v<=12;v+=4) {
        sms_write(&cart,0xfffc,v);
        sms_write(&cart,0x8000,v);
        sms_write(&cart,0xbfff,v+1);
    }
    for (int v=8;v<=12;v+=4) {
        sms_write(&cart,0xfffc,v);
        assert(sms_read(&cart,0x8000)==v && sms_read(&cart,0xbfff)==v+1);
    }
    sms_write(&cart,0xfffc,0);
    assert(sms_read(&cart,0x8000)==0xa3);
    sms_init(&cart,image,49152,SMS_SEGA,ram);
    for (int b=0;b<256;b++) {
        sms_write(&cart,0xfffe,b);
        assert(sms_read(&cart,0x4400)==0xa0+b%3);
        assert(cart.offset[1]+16384<=cart.size);
    }
    sms_init(&cart,image,size,SMS_CODEMASTERS,ram);
    sms_write(&cart,0,3);
    sms_write(&cart,0x4000,129);
    sms_write(&cart,0xa000,55);
    assert(sms_read(&cart,0)==0xa3 && sms_read(&cart,0xa000)==55);
    puts("PASS SMS parser, exact AY patch, banking, aliases and volatile SRAM");
    return 0;
}
