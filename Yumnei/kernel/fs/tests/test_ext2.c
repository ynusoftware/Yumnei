#include "../ext2.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t disk[64][1024];
static void p16(uint8_t *p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void p32(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}

static int read_block(void *context,uint32_t block,void *buffer,size_t length){
    (void)context;if(block>=64||length!=1024)return -1;memcpy(buffer,disk[block],length);return 0;
}
static int write_block(void *context,uint32_t block,const void *buffer,size_t length){
    (void)context;if(block>=64||length!=1024)return -1;memcpy(disk[block],buffer,length);return 0;
}
static uint8_t *inode_raw(uint32_t number){
    uint32_t offset=(number-1u)*128u;return disk[5+offset/1024]+offset%1024;
}
static void inode(uint32_t number,uint16_t mode,uint32_t size,uint32_t data_block){
    uint8_t *raw=inode_raw(number);p16(raw,mode);p32(raw+4,size);p32(raw+40,data_block);
}
static uint32_t dirent(uint8_t *p,uint32_t ino,uint16_t record,uint8_t name_len,const char *name){
    p32(p,ino);p16(p+4,record);p[6]=name_len;p[7]=1;memcpy(p+8,name,name_len);return record;
}
static void setup(void){
    memset(disk,0,sizeof(disk));uint8_t *sb=disk[1];
    p32(sb+0,16);p32(sb+4,64);p32(sb+20,1);p32(sb+24,0);
    p32(sb+12,49);p32(sb+16,3);p32(sb+32,63);p32(sb+40,16);
    p16(sb+56,0xef53);p32(sb+76,1);p32(sb+84,11);
    p16(sb+88,128);p32(sb+96,2);
    p32(disk[2],3);p32(disk[2]+4,4);p32(disk[2]+8,5);
    p16(disk[2]+12,49);p16(disk[2]+14,3);p16(disk[2]+16,2);
    for(unsigned i=0;i<14;i++)disk[3][i/8]|=(uint8_t)(1u<<(i%8));
    for(unsigned i=0;i<13;i++)disk[4][i/8]|=(uint8_t)(1u<<(i%8));
    inode(2,0x41ed,1024,7);inode(11,0x41ed,1024,8);inode(12,0x81a4,4,9);
    p16(inode_raw(2)+26,3);p16(inode_raw(11)+26,2);p16(inode_raw(12)+26,1);
    inode(13,0x81a4,269u*1024u,14);
    p32(inode_raw(13)+40u+12u*4u,10); /* single-indirect table */
    p32(inode_raw(13)+40u+13u*4u,11); /* double-indirect table */
    p32(disk[11],12);p32(disk[12],13);memcpy(disk[13],"DIND",4);
    uint8_t *root=disk[7];uint32_t off=0;off+=dirent(root+off,2,12,1,".");off+=dirent(root+off,2,12,2,"..");dirent(root+off,11,1024-off,3,"exf");
    uint8_t *exf=disk[8];off=0;off+=dirent(exf+off,11,12,1,".");off+=dirent(exf+off,2,12,2,"..");dirent(exf+off,12,1024-off,8,"test.yex");
    memcpy(disk[9],"YEX1",4);
}
int main(void){
    setup();struct yn_ext2 fs;struct yn_ext2_inode found;uint32_t ino=0;
    assert(yn_ext2_mount(&fs,read_block,write_block,NULL,64)==0);
    assert(yn_ext2_lookup(&fs,"/exf/test.yex",&found,&ino)==0);
    assert(ino==12&&found.size==4);
    char data[4];assert(yn_ext2_read_file(&fs,&found,0,data,sizeof(data))==0);
    assert(memcmp(data,"YEX1",4)==0);
    assert(yn_ext2_write_file(&fs,ino,"EDIT",4)==0);
    assert(yn_ext2_lookup(&fs,"/exf/test.yex",&found,&ino)==0);
    assert(found.size==4);
    assert(yn_ext2_read_file(&fs,&found,0,data,sizeof(data))==0);
    assert(memcmp(data,"EDIT",4)==0);
    struct yn_ext2_inode large;assert(yn_ext2_read_inode(&fs,13,&large)==0);
    assert(large.size == 269u * 1024u);
    assert(yn_ext2_read_file(&fs,&large,268u*1024u,data,sizeof(data))==0);
    assert(memcmp(data,"DIND",4)==0);
    assert(yn_ext2_lookup(&fs,"/missing",&found,NULL)!=0);
    assert(yn_ext2_remove(&fs,11,"test.yex",0)==0);
    assert(yn_ext2_lookup(&fs,"/exf/test.yex",&found,NULL)!=0);
    uint32_t newdir=0;
    assert(yn_ext2_mkdir(&fs,11,"empty",&newdir)==0);
    uint32_t child=0;
    assert(yn_ext2_create_file(&fs,newdir,"child",&child)==0);
    assert(yn_ext2_remove(&fs,11,"empty",1)!=0);
    assert(yn_ext2_remove(&fs,newdir,"child",0)==0);
    assert(yn_ext2_remove(&fs,11,"empty",1)==0);
    assert(yn_ext2_lookup(&fs,"/exf/empty",&found,NULL)!=0);
    puts("Yumnei ext2 mount, lookup, read, overwrite and remove tests passed");
    return 0;
}
