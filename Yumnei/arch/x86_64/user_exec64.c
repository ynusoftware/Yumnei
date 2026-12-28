#include "user_exec64.h"
#include "../../kernel/user/yex.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define USER_BASE 0x40000000ull
#define USER_REGION_SIZE 0x200000ull
#define USER_STACK_SIZE 0x10000ull
#define USER_STACK_BASE (USER_BASE + USER_REGION_SIZE - USER_STACK_SIZE)
#define USER_STACK_TOP (USER_BASE + USER_REGION_SIZE)
#define USER_IMAGE_MAX 0x100000u
#define PAGE_SIZE 4096u
#define PAGE_PRESENT 1ull
#define PAGE_WRITE 2ull
#define PAGE_USER 4ull

extern uint64_t boot_gdt[];
extern uint64_t boot_pml4[];
extern uint64_t boot_pdpt[];
extern void yn_int80_stub(void);
extern void (*const yn_exception_stubs[32])(void);
extern void yn_enter_user(uint64_t entry,uint64_t stack);
extern void yn_console_write(const char *data,size_t length);

struct tss64 {
    uint32_t reserved0;
    uint64_t rsp0,rsp1,rsp2;
    uint64_t reserved1;
    uint64_t ist1,ist2,ist3,ist4,ist5,ist6,ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

struct idt_gate {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t attributes;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t reserved;
} __attribute__((packed));

struct idt_pointer { uint16_t limit; uint64_t base; } __attribute__((packed));

struct yn_int_frame {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8;
    uint64_t rbp,rdi,rsi,rdx,rcx,rbx,rax;
    uint64_t rip,cs,rflags,rsp,ss;
};

static struct tss64 tss;
static struct idt_gate idt[256] __attribute__((aligned(16)));
static uint64_t user_pd[512] __attribute__((aligned(4096)));
static uint64_t user_pt[512] __attribute__((aligned(4096)));
static uint8_t user_image[USER_IMAGE_MAX] __attribute__((aligned(4096)));
static uint8_t user_stack[USER_STACK_SIZE] __attribute__((aligned(4096)));
static uint8_t kernel_user_stack[65536] __attribute__((aligned(16)));
static uint32_t user_image_bytes;
extern volatile uint8_t yn_user_exit_requested;
static volatile int user_exit_status;

static void set_gate(unsigned vector,void (*handler)(void),uint8_t attributes){
    uint64_t address=(uint64_t)(uintptr_t)handler;
    idt[vector].offset_low=(uint16_t)address;
    idt[vector].selector=0x08;
    idt[vector].ist=0;
    idt[vector].attributes=attributes;
    idt[vector].offset_mid=(uint16_t)(address>>16);
    idt[vector].offset_high=(uint32_t)(address>>32);
    idt[vector].reserved=0;
}
static void load_tss_descriptor(void){
    uint64_t base=(uint64_t)(uintptr_t)&tss;
    uint64_t limit=sizeof(tss)-1u;
    boot_gdt[5]=(limit&0xffffu)|((base&0xffffffu)<<16)|
        (0x89ull<<40)|((limit&0xf0000u)<<32)|((base&0xff000000ull)<<32);
    boot_gdt[6]=base>>32;
    tss.rsp0=(uint64_t)(uintptr_t)(kernel_user_stack+sizeof(kernel_user_stack));
    tss.iomap_base=sizeof(tss);
    uint16_t selector=0x28;
    __asm__ volatile("ltr %0"::"r"(selector));
}
static int map_user_region(void){
    memset(user_pd,0,sizeof(user_pd));
    memset(user_pt,0,sizeof(user_pt));
    boot_pml4[0]|=PAGE_USER;
    boot_pdpt[1]=(uint64_t)(uintptr_t)user_pd|PAGE_PRESENT|PAGE_WRITE|PAGE_USER;
    user_pd[0]=(uint64_t)(uintptr_t)user_pt|PAGE_PRESENT|PAGE_WRITE|PAGE_USER;
    uint64_t image_pages=(USER_IMAGE_MAX+PAGE_SIZE-1u)/PAGE_SIZE;
    for(uint64_t i=0;i<image_pages;i++)
        user_pt[i]=((uint64_t)(uintptr_t)(user_image+i*PAGE_SIZE)&~0xfffull)|PAGE_PRESENT|PAGE_WRITE|PAGE_USER;
    for(uint64_t i=0;i<USER_STACK_SIZE/PAGE_SIZE;i++){
        uint64_t index=(USER_STACK_BASE-USER_BASE)/PAGE_SIZE+i;
        user_pt[index]=((uint64_t)(uintptr_t)(user_stack+i*PAGE_SIZE)&~0xfffull)|PAGE_PRESENT|PAGE_WRITE|PAGE_USER;
    }
    uint64_t cr3;__asm__ volatile("mov %%cr3,%0":"=r"(cr3));__asm__ volatile("mov %0,%%cr3"::"r"(cr3):"memory");
    return 0;
}
int yn_user_init(void){
    memset(&tss,0,sizeof(tss));memset(idt,0,sizeof(idt));
    load_tss_descriptor();
    for(unsigned v=0;v<32;v++)set_gate(v,yn_exception_stubs[v],0x8e);
    set_gate(0x80,yn_int80_stub,0xee); /* present, DPL3, interrupt gate */
    struct idt_pointer pointer={(uint16_t)(sizeof(idt)-1u),(uint64_t)(uintptr_t)idt};
    __asm__ volatile("lidt %0"::"m"(pointer));
    return map_user_region();
}
extern int64_t yn_syscall(uint64_t number,uint64_t a,uint64_t b,uint64_t c);
int yn_user_range(uint64_t address,uint64_t length){
    if(length>USER_REGION_SIZE||address>UINT64_MAX-length)return 0;
    uint64_t end=address+length;
    uint64_t image_end=USER_BASE+user_image_bytes;
    if(address>=USER_BASE&&end<=image_end)return 1;
    if(address>=USER_STACK_BASE&&end<=USER_STACK_TOP)return 1;
    return length==0;
}
void yn_user_syscall_dispatch(struct yn_int_frame *frame){
    if(!frame)return;
    switch(frame->rax){
    case 0: /* exit(status in rdi) */
        user_exit_status=(int)frame->rdi;
        yn_user_exit_requested=1;
        break;
    case 1: /* write(fd in rdi, buffer in rsi, length in rdx) */
        if((frame->rdi!=1u&&frame->rdi!=2u)||frame->rdx>4096u||
           !yn_user_range(frame->rsi,frame->rdx)){
            frame->rax=(uint64_t)-1;
            break;
        }
        yn_console_write((const char *)(uintptr_t)frame->rsi,(size_t)frame->rdx);
        frame->rax=frame->rdx;
        break;
    default:
        frame->rax=(uint64_t)yn_syscall(frame->rax,frame->rdi,frame->rsi,frame->rdx);
        break;
    }
}
void yn_exception_dispatch(uint64_t vector,uint64_t cs){
    char number[2]={(char)('0'+vector/10u),(char)('0'+vector%10u)};
    int from_user=(cs&3u)==3u;
    const char *text=from_user?"\nyex: program crashed, CPU exception ":"\nYumnei: fatal kernel exception ";
    yn_console_write(text,strlen(text));
    yn_console_write(number,2);
    yn_console_write("\n",1);
    if(!from_user)for(;;)__asm__ volatile("cli; hlt");
    user_exit_status=-(int)(128u+vector);
    yn_user_exit_requested=1;
}
int yn_yex_execute(const void *file,size_t size){
    struct yn_yex_image image;
    if(yn_yex_validate(file,size,&image)!=0)return -1;
    const struct yn_yex_header *h=image.header;
    uint64_t memory_size=h->code_size+h->data_size+h->bss_size;
    if(memory_size>USER_IMAGE_MAX||memory_size==0||h->stack_size>USER_STACK_SIZE)return -1;
    memset(user_image,0,sizeof(user_image));
    memcpy(user_image,image.code,(size_t)h->code_size);
    if(h->data_size)memcpy(user_image+h->code_size,image.data,(size_t)h->data_size);
    user_image_bytes=(uint32_t)memory_size;
    memset(user_stack,0,sizeof(user_stack));
    yn_user_exit_requested=0;user_exit_status=0;
    tss.rsp0=(uint64_t)(uintptr_t)(kernel_user_stack+sizeof(kernel_user_stack));
    yn_enter_user(USER_BASE+h->entry_offset,USER_STACK_TOP-8u);
    return yn_user_exit_requested?user_exit_status:-1;
}
