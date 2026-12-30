/* Accounts, passwords, permissions, raex and shd. Included once by kernel64.c.
   The kernel owns the current identity (logged_in_user), so user programs
   cannot change it; built-in commands run here with that identity and
   syscalls check it (see may_access). Passwords live in /etc/userpw as
   user:salt16hex:sha256(salt||pw, 20000 rounds)hex; a user with no entry
   passes authentication without a prompt. /etc/raexers lists who may use
   raex (one user per line); root always may. */
#ifndef YUMNEI_ACCOUNTS64_H
#define YUMNEI_ACCOUNTS64_H

#define ACCOUNT_FILE_MAX 8192u
#define PW_ROUNDS 20000u
#define RAEX_CACHE_MS 300000ull

/* ---- SHA-256 ---- */
static void sha256(const uint8_t *data, size_t length, uint8_t out[32])
{
    static const uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    size_t blocks=(length+9u+63u)/64u;
    for(size_t block=0;block<blocks;block++){
        uint32_t w[64],v[8];
        for(unsigned i=0;i<64u;i++){
            size_t at=block*64u+i;
            uint8_t byte=at<length?data[at]:at==length?0x80u:0u;
            if(block==blocks-1u&&i>=56u)byte=(uint8_t)(((uint64_t)length*8u)>>((63u-i)*8u));
            if(!(i&3u))w[i/4u]=0;
            w[i/4u]|=(uint32_t)byte<<(24u-8u*(i&3u));
        }
#define ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))
        for(unsigned i=16;i<64u;i++)
            w[i]=w[i-16]+(ROR(w[i-15],7)^ROR(w[i-15],18)^(w[i-15]>>3))+w[i-7]+
                 (ROR(w[i-2],17)^ROR(w[i-2],19)^(w[i-2]>>10));
        for(unsigned i=0;i<8u;i++)v[i]=h[i];
        for(unsigned i=0;i<64u;i++){
            uint32_t t1=v[7]+(ROR(v[4],6)^ROR(v[4],11)^ROR(v[4],25))+((v[4]&v[5])^(~v[4]&v[6]))+k[i]+w[i];
            uint32_t t2=(ROR(v[0],2)^ROR(v[0],13)^ROR(v[0],22))+((v[0]&v[1])^(v[0]&v[2])^(v[1]&v[2]));
            for(unsigned j=7;j;j--)v[j]=v[j-1];
            v[4]+=t1;v[0]=t1+t2;
        }
#undef ROR
        for(unsigned i=0;i<8u;i++)h[i]+=v[i];
    }
    for(unsigned i=0;i<32u;i++)out[i]=(uint8_t)(h[i/4u]>>(24u-8u*(i&3u)));
}

static void hex_bytes(const uint8_t *in,size_t n,char *out)
{
    static const char digits[]="0123456789abcdef";
    for(size_t i=0;i<n;i++){out[i*2u]=digits[in[i]>>4];out[i*2u+1u]=digits[in[i]&15u];}
    out[n*2u]=0;
}
static void password_hash(const char *salt,const char *password,char out[65])
{
    uint8_t buffer[32+16+128],digest[32];
    size_t s=strlen(salt),p=strlen(password);
    if(s>16u)s=16u;
    if(p>127u)p=127u;
    memcpy(buffer,salt,s);memcpy(buffer+s,password,p);
    sha256(buffer,s+p,digest);
    for(unsigned i=1;i<PW_ROUNDS;i++){
        memcpy(buffer,digest,32);memcpy(buffer+32,salt,s);memcpy(buffer+32+s,password,p);
        sha256(buffer,32u+s+p,digest);
    }
    hex_bytes(digest,32,out);
    memset(buffer,0,sizeof(buffer));
}

/* ---- account files ---- */
static char account_text[ACCOUNT_FILE_MAX];
static size_t load_text(const char *path)
{
    size_t size=0;
    if(yn_rootfs_read(path,account_text,sizeof(account_text)-1u,&size)!=0)size=0;
    account_text[size]=0;
    return size;
}
/* Return the line of account_text whose first field is name, or NULL. */
static char *find_line(const char *name)
{
    size_t n=strlen(name);
    for(char *line=account_text;*line;){
        if(!strncmp(line,name,n)&&(line[n]==':'||line[n]=='\n'||line[n]=='\r'||!line[n]))return line;
        while(*line&&*line!='\n')line++;
        if(*line)line++;
    }
    return NULL;
}
static int valid_name(const char *name)
{
    size_t n=strlen(name);
    if(!n||n>31u)return 0;
    for(size_t i=0;i<n;i++){
        char c=name[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;
    }
    return 1;
}
static int account_exists(const char *name)
{
    if(!valid_name(name))return 0;
    load_text("/etc/passwd");
    char *line=find_line(name);
    return line&&line[strlen(name)]==':';
}
static int password_entry(const char *user,char salt[17],char hash[65])
{
    load_text("/etc/userpw");
    char *line=find_line(user);
    if(!line)return 0;
    char *p=line+strlen(user);
    if(*p!=':')return 0;
    p++;
    unsigned i=0;
    while(*p&&*p!=':'&&*p!='\n'&&i<16u)salt[i++]=*p++;
    salt[i]=0;
    if(*p!=':')return 0;
    p++;
    for(i=0;*p&&*p!='\n'&&*p!='\r'&&i<64u;)hash[i++]=*p++;
    hash[i]=0;
    return strlen(hash)==64u;
}
static int read_password(const char *prompt,char *buffer,size_t capacity)
{
    console_write(prompt);
    size_t n=0;
    for(;;){
        char c=keyboard_getchar();
        if(c=='\n'||c=='\r'){console_write("\n");buffer[n]=0;return (int)n;}
        if(c==8||c==127){if(n)n--;continue;}
        if(c>=32&&c<127&&n<capacity-1u)buffer[n++]=c;
    }
}
/* Ask for the user's password. A user with none registered passes. */
static int authenticate(const char *user,int non_interactive)
{
    char salt[17],hash[65],typed[128],got[65];
    if(!password_entry(user,salt,hash))return 1;
    if(non_interactive){console_write("raex: a password is required\n");return 0;}
    for(int attempt=0;attempt<3;attempt++){
        char prompt[64]="password for ";
        strcat(prompt,user);strcat(prompt,": ");
        read_password(prompt,typed,sizeof(typed));
        password_hash(salt,typed,got);
        memset(typed,0,sizeof(typed));
        if(!strcmp(got,hash))return 1;
        console_write("Sorry, try again.\n");
    }
    return 0;
}
static int set_password(const char *user,const char *password)
{
    static char out[ACCOUNT_FILE_MAX+128u];
    size_t used=0,n=strlen(user);
    load_text("/etc/userpw");
    for(char *line=account_text;*line;){
        char *end=line;
        while(*end&&*end!='\n')end++;
        if(*end)end++;
        if(strncmp(line,user,n)||line[n]!=':'){memcpy(out+used,line,(size_t)(end-line));used+=(size_t)(end-line);}
        line=end;
    }
    if(*password){
        uint64_t seed[2]={net_tsc(),net_ms()};
        uint8_t digest[32];char salt[17],hash[65];
        sha256((const uint8_t *)seed,sizeof(seed),digest);
        hex_bytes(digest,8,salt);
        password_hash(salt,password,hash);
        if(used+n+84u>=ACCOUNT_FILE_MAX)return -1;
        memcpy(out+used,user,n);used+=n;out[used++]=':';
        memcpy(out+used,salt,16);used+=16;out[used++]=':';
        memcpy(out+used,hash,64);used+=64;out[used++]='\n';
    }
    return yn_rootfs_write("/etc/userpw",out,used);
}

/* ---- identity and permissions ---- */
static int is_root(void){return !strcmp(logged_in_user,"root");}
static void become(const char *user)
{
    memcpy(logged_in_user,user,strlen(user)+1u);
    yn_rootfs_set_home(logged_in_user);
}
static int inside(const char *path,const char *directory)
{
    size_t n=strlen(directory);
    return !strncmp(path,directory,n)&&(!path[n]||path[n]=='/');
}
/* mode: 0 read/list, 1 write an existing file, 2 create/remove an entry.
   Root may do everything. Other users: full access inside their own home,
   read access everywhere else except other homes and /etc/userpw, writes
   only under /tmp (plus existing files under /dev, e.g. /dev/console).
   Mounted removable media is read-only for everyone (rootfs enforces). */
static int may_access(const char *path,int mode)
{
    char full[YN_EXT2_PATH_MAX];
    if(yn_rootfs_normalize(path,full,sizeof(full))!=0)return 0;
    if(is_root())return 1;
    const char *home=yn_rootfs_home();
    if(inside(full,home))return mode!=2||strcmp(full,home)!=0;
    if(!strncmp(full,"/home/",6u))return 0;
    if(!strcmp(full,"/etc/userpw"))return 0;
    if(!mode)return 1;
    if(inside(full,"/tmp"))return strcmp(full,"/tmp")!=0;
    return inside(full,"/dev")&&mode==1;
}
static void enter_account(const char *user)
{
    become(user);
    if(!is_root())(void)yn_rootfs_mkdir(yn_rootfs_home()); /* fails harmlessly if present */
    if(yn_rootfs_chdir(yn_rootfs_home())!=0)(void)yn_rootfs_chdir("/");
}

/* ---- swusr and regpw ---- */
static void command_swusr(int argc,char **argv)
{
    const char *target=argc>1?argv[1]:"root";
    if(argc>2){console_write("Usage: swusr [user]\n");return;}
    if(!account_exists(target)){console_write("swusr: unknown user\n");return;}
    if(!is_root()&&!authenticate(target,0)){console_write("swusr: authentication failure\n");return;}
    enter_account(target);
}
static void command_regpw(int argc,char **argv)
{
    static char target[32];
    const char *name=argc>1?argv[1]:logged_in_user;
    if(argc>2){console_write("Usage: regpw [user]\n");return;}
    if(!account_exists(name)){console_write("regpw: unknown user\n");return;}
    memcpy(target,name,strlen(name)+1u);
    if(!is_root()){
        if(strcmp(target,logged_in_user)){console_write("regpw: only root can change another user's password\n");return;}
        if(!authenticate(target,0)){console_write("regpw: authentication failure\n");return;}
    }
    char first[128],second[128];
    read_password("New password (empty removes it): ",first,sizeof(first));
    read_password("Retype new password: ",second,sizeof(second));
    if(strcmp(first,second))console_write("regpw: passwords do not match\n");
    else if(set_password(target,first))console_write("regpw: cannot write /etc/userpw\n");
    else console_write(*first?"Password registered.\n":"Password removed.\n");
    memset(first,0,sizeof(first));memset(second,0,sizeof(second));
}

/* ---- shd ---- */
static inline void io_out8(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline void io_out16(uint16_t p,uint16_t v){__asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p));}
static const uint8_t *acpi_table(uint64_t address)
{
    const uint8_t *header=(const uint8_t *)yn_map_phys(address,36u,0);
    if(!header)return NULL;
    uint32_t length=*(const uint32_t *)(header+4);
    if(length<36u||length>0x100000u)return NULL;
    return (const uint8_t *)yn_map_phys(address,length,0);
}
/* ACPI S5 (soft off): PM1 control ports from the FADT, sleep types from \_S5. */
static void acpi_power_off(void)
{
    const uint8_t *rsdp=NULL;
    for(uintptr_t a=0xe0000u;a<0x100000u;a+=16u)
        if(!memcmp((const void *)a,"RSD PTR ",8u)){rsdp=(const uint8_t *)a;break;}
    if(!rsdp){
        /* UEFI RSDP pointer lives in the EFI system table (Boot64 passes only
           the Multiboot2 info here, so also probe the first 1 MiB EBDA area
           already done above; nothing else is reachable portably). */
        return;
    }
    uint8_t revision=rsdp[15];
    uint64_t root_address;
    if(revision>=2u){
        const uint8_t *x=(const uint8_t *)yn_map_phys(*(const uint64_t *)(rsdp+24),36u,0);
        if(!x)return;
        root_address=*(const uint64_t *)(x+24); /* XSDT */
    }else{
        root_address=*(const uint32_t *)(rsdp+16); /* RSDT */
    }
    const uint8_t *rsdt=acpi_table(root_address);
    if(!rsdt)return;
    int is_xsdt=revision>=2u;
    uint32_t count=(*(const uint32_t *)(rsdt+4)-(is_xsdt?36u:36u))/(is_xsdt?8u:4u),entries[64];
    if(count>64u)count=64u;
    for(uint32_t i=0;i<count;i++)
        entries[i]=is_xsdt?*(const uint32_t *)(rsdt+36+i*8u):*(const uint32_t *)(rsdt+36+i*4u);
    /* XSDT entries are 64-bit; keep the low half for the FADT fetch below by
       re-reading them when needed. */
    for(uint32_t i=0;i<count;i++){
        uint64_t entry_address=is_xsdt?*(const uint64_t *)(rsdt+36+i*8u):entries[i];
        const uint8_t *fadt=acpi_table(entry_address);
        if(!fadt||memcmp(fadt,"FACP",4u))continue;
        uint32_t dsdt_address=*(const uint32_t *)(fadt+40),smi=*(const uint32_t *)(fadt+48);
        uint16_t pm1a=(uint16_t)*(const uint32_t *)(fadt+64),pm1b=(uint16_t)*(const uint32_t *)(fadt+68);
        uint8_t enable=fadt[52];
        const uint8_t *dsdt=acpi_table(dsdt_address);
        if(!dsdt||!pm1a)return;
        uint32_t length=*(const uint32_t *)(dsdt+4);
        for(uint32_t at=36;at+12u<length;at++){
            if(memcmp(dsdt+at,"_S5_",4u)||dsdt[at+4]!=0x12u)continue;
            const uint8_t *p=dsdt+at+5;
            p+=((*p&0xc0u)>>6)+2u;             /* package length, element count */
            if(*p==0x0au)p++;
            uint16_t a=(uint16_t)(*p++&7u);
            if(*p==0x0au)p++;
            uint16_t b=(uint16_t)(*p&7u);
            if(smi&&enable){io_out8((uint16_t)smi,enable);for(uint64_t end=net_ms()+100u;net_ms()<end;){}}
            io_out16(pm1a,(uint16_t)((a<<10)|0x2000u));
            if(pm1b)io_out16(pm1b,(uint16_t)((b<<10)|0x2000u));
            return;
        }
        return;
    }
}
static void command_shd(int argc,char **argv)
{
    int restart=argc==2&&!strcmp(argv[1],"-rs");
    if(argc>1&&!restart){console_write("Usage: shd [-rs]\n");return;}
    if(!is_root()){console_write("shd: permission denied (try: raex shd)\n");return;}
    __asm__ volatile("cli");
    if(restart){
        console_write("Restarting...\n");
        /* A warm-booting BIOS expects a clean keyboard controller: drain
           any pending output bytes (e.g. key-release scancodes) before
           pulsing reset, or POST keyboard init trips over the stale byte
           ("Keyboard error" from the firmware/Limine). */
        for(uint32_t i=0;i<100000u&&(net_inb(0x64)&1u);i++)(void)net_inb(0x60);
        for(uint32_t i=0;i<1000000u&&(net_inb(0x64)&2u);i++)__asm__ volatile("pause");
        io_out8(0x64,0xfe);
        /* If the pulse reset the CPU we never get here. If it did not, the
           keyboard may answer with a BAT byte: drain a short window so the
           controller is clean for the CF9 reset that follows. */
        for(uint64_t end=net_ms()+100u;net_ms()<end;){
            if(net_inb(0x64)&1u)(void)net_inb(0x60);
        }
        io_out8(0xcf9,0x06);
        for(uint64_t end=net_ms()+200u;net_ms()<end;){
            if(net_inb(0x64)&1u)(void)net_inb(0x60);
        }
        struct {uint16_t limit;uint64_t base;} __attribute__((packed)) empty={0,0};
        __asm__ volatile("lidt %0; int3"::"m"(empty));
    }else{
        console_write("Shutting down...\n");
        acpi_power_off();
        for(uint64_t end=net_ms()+1000u;net_ms()<end;){}
        io_out16(0x604,0x2000);io_out16(0xb004,0x2000);io_out16(0x4004,0x3400); /* emulators */
        console_write("It is now safe to turn off the computer.\n");
    }
    for(;;)__asm__ volatile("cli; hlt");
}

/* ---- raex ---- */
static char raex_cached_user[32];
static uint64_t raex_cached_until;
/* /etc/raexers lists who may use raex, one user per line. root always may. */
static int may_raex(const char *user)
{
    if(!strcmp(user,"root"))return 1;
    load_text("/etc/raexers");
    return find_line(user)!=NULL;
}
static int raex_authorize(int non_interactive)
{
    if(is_root())return 1;
    if(!may_raex(logged_in_user)){
        console_write(logged_in_user);console_write(" is not in /etc/raexers.\n");return 0;
    }
    if(strcmp(raex_cached_user,logged_in_user)||net_ms()>=raex_cached_until){
        if(!authenticate(logged_in_user,non_interactive))return 0;
    }
    memcpy(raex_cached_user,logged_in_user,strlen(logged_in_user)+1u);
    raex_cached_until=net_ms()+RAEX_CACHE_MS;
    return 1;
}
#endif
