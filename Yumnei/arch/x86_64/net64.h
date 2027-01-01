/* Small polled Intel e1000/IPv4/UDP/TCP/HTTP stack for fetin.
   Normal disk root remains ext2; networking has no ISO or virtual-filesystem role. */
#ifndef YUMNEI_NET64_H
#define YUMNEI_NET64_H

extern uint64_t boot_pdpt[];
static uint64_t net_pd[512] __attribute__((aligned(4096)));
#define NET_RX 32u
#define NET_TX 8u
#define NET_MAX 274432u
struct net_rx {uint64_t address;uint16_t length,checksum;uint8_t status,errors;uint16_t special;};
struct net_tx {uint64_t address;uint16_t length;uint8_t cso,command,status,css;uint16_t special;};
static volatile struct net_rx net_rx[NET_RX] __attribute__((aligned(16)));
static volatile struct net_tx net_tx[NET_TX] __attribute__((aligned(16)));
static uint8_t net_rx_data[NET_RX][2048],net_tx_data[NET_TX][2048];
static volatile uint32_t *net_regs;
static unsigned net_rx_at,net_tx_at;
static uint8_t net_mac[6],net_gateway_mac[6];
static uint32_t net_ip,net_mask,net_gateway,net_dns,net_dns2;
static int net_link_up,net_dhcp_offers,net_dhcp_acks,net_dhcp_naks;
static int net_frames_seen,net_udp68_seen;
static uint32_t net_dns_queries,net_dns_arpfail,net_dns_replies,net_dns_parsed,net_dns_last_server;
static uint64_t net_ticks_per_ms;
static uint8_t net_frame[1600];

static inline void net_outb(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline uint8_t net_inb(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
static uint32_t net_pci_read(uint32_t address)
{
    uint32_t value;
    __asm__ volatile("outl %0,%1"::"a"(address),"Nd"((uint16_t)0xcf8));
    __asm__ volatile("inl %1,%0":"=a"(value):"Nd"((uint16_t)0xcfc));
    return value;
}
static void net_pci_write(uint32_t address,uint32_t value)
{
    __asm__ volatile("outl %0,%1"::"a"(address),"Nd"((uint16_t)0xcf8));
    __asm__ volatile("outl %0,%1"::"a"(value),"Nd"((uint16_t)0xcfc));
}
static uint64_t net_tsc(void){uint32_t a,d;__asm__ volatile("rdtsc":"=a"(a),"=d"(d));return ((uint64_t)d<<32)|a;}
static uint64_t net_ms(void){return net_ticks_per_ms?net_tsc()/net_ticks_per_ms:net_tsc()/1000000ull;}
static void net_calibrate(void)
{
    net_outb(0x61,(uint8_t)((net_inb(0x61)&~2u)|1u));
    net_outb(0x43,0xb0);net_outb(0x42,11932u&255u);net_outb(0x42,11932u>>8);
    uint64_t start=net_tsc();
    for(uint32_t i=0;i<100000000u&&!(!(net_inb(0x61)&0x20u));++i){}
    net_ticks_per_ms=(net_tsc()-start)/10u;
    if(!net_ticks_per_ms)net_ticks_per_ms=1000000u;
}
static void put16(uint8_t *p,uint32_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static void put32(uint8_t *p,uint32_t v){put16(p,v>>16);put16(p+2,v);}
static uint32_t get16(const uint8_t *p){return ((uint32_t)p[0]<<8)|p[1];}
static uint32_t get32(const uint8_t *p){return (get16(p)<<16)|get16(p+2);}
static int net_init(void)
{
    uint32_t device=0;
    for(uint32_t bus=0;bus<256u&&!device;++bus)
        for(uint32_t slot=0;slot<32u;++slot){
            uint32_t address=0x80000000u|(bus<<16)|(slot<<11);
            uint32_t id=net_pci_read(address);
            if(id==0x100e8086u||id==0x100f8086u||id==0x10048086u){device=address;break;}
        }
    if(!device)return -1;
    net_pci_write(device|4u,net_pci_read(device|4u)|6u);
    uint32_t bar=net_pci_read(device|0x10u)&~15u;
    if(bar<0xc0000000u)return -1;
    for(unsigned i=0;i<512u;++i)net_pd[i]=(0xc0000000ull+((uint64_t)i<<21))|0x9b;
    boot_pdpt[3]=(uint64_t)(uintptr_t)net_pd|3u;
    __asm__ volatile("mov %%cr3,%%rax;mov %%rax,%%cr3":::"rax","memory");
    net_regs=(volatile uint32_t*)(uintptr_t)bar;
    net_calibrate();
    net_regs[0x00d8/4]=0xffffffffu;
    /* Device reset (CTRL.RST): several e1000 emulations (notably
       VirtualBox's) leave the receive path wedged unless the device is
       reset first; QEMU's model tolerates skipping it. */
    net_regs[0x0000/4]|=(1u<<26);
    for(uint64_t end=net_ms()+1000u;net_ms()<end;){
        if(!(net_regs[0x0000/4]&(1u<<26)))break;
        __asm__ volatile("pause");
    }
    net_regs[0x00d8/4]=0xffffffffu;
    /* Ask for link-up with auto-negotiation (CTRL.SLU|ASDE). QEMU's e1000
       model links up by default; VirtualBox's 82540EM often stays down
       until the driver sets these, which silently drops DHCP traffic. */
    net_regs[0x0000/4]|=(1u<<5)|(1u<<6);
    uint32_t low=net_regs[0x5400/4],high=net_regs[0x5404/4];
    for(int i=0;i<4;++i)net_mac[i]=(uint8_t)(low>>(8*i));
    net_mac[4]=(uint8_t)high;net_mac[5]=(uint8_t)(high>>8);
    if(!(net_mac[0]|net_mac[1]|net_mac[2]|net_mac[3]|net_mac[4]|net_mac[5])){
        /* No ROM MAC visible: fall back to a locally administered one. */
        net_mac[0]=0x02;net_mac[1]=0x59;net_mac[2]=0x4d;
        net_mac[3]=0x4e;net_mac[4]=0x31;net_mac[5]=0x32;
    }
    /* Program RAL0 explicitly with the Address-Valid bit set: some e1000
       emulations (VirtualBox) drop unicast RX until RAL is written. */
    low=0;
    for(int i=0;i<4;++i)low|=(uint32_t)net_mac[i]<<(8*i);
    high=((uint32_t)net_mac[4]|((uint32_t)net_mac[5]<<8))|0x80000000u;
    net_regs[0x5400/4]=low;
    net_regs[0x5404/4]=high;
    for(int i=0;i<128;++i)net_regs[0x5200/4+i]=0;
    for(int i=0;i<NET_RX;++i){net_rx[i].address=(uintptr_t)net_rx_data[i];net_rx[i].status=0;}
    net_regs[0x2800/4]=(uint32_t)(uintptr_t)net_rx;net_regs[0x2808/4]=sizeof(net_rx);
    net_regs[0x2810/4]=0;net_regs[0x2818/4]=NET_RX-1;
    net_regs[0x0100/4]=0x0400801a&~0x18u;
    for(int i=0;i<NET_TX;++i)net_tx[i].status=1;
    net_regs[0x3800/4]=(uint32_t)(uintptr_t)net_tx;
    net_regs[0x3808/4]=sizeof(net_tx);net_regs[0x3810/4]=0;net_regs[0x3818/4]=0;
    /* RCTL: keep existing threshold bits, but enable BAM (bit15, accept
       broadcast) and MPE (bit4, multicast). Without BAM the e1000 drops
       DHCP OFFER/ACK broadcast frames — VirtualBox's emulation enforces
       this while QEMU's model is lenient. EN(1)+UPE(3) already set. */
    net_regs[0x0400/4]=0x0004010a|0x00008010u;
    /* Wait (bounded) for the link to come up before DHCP relies on it. */
    net_link_up=0;
    for(uint64_t end=net_ms()+3000u;net_ms()<end;){
        if(net_regs[0x0008/4]&2u){net_link_up=1;break;} /* STATUS.LU */
        __asm__ volatile("pause");
    }
    return 0;
}
static void net_send(const uint8_t *to,uint32_t type,const uint8_t *payload,size_t n)
{
    unsigned i=net_tx_at;
    for(uint32_t spin=0;!(net_tx[i].status&1u)&&spin<10000000u;++spin){}
    uint8_t *frame=net_tx_data[i];
    memcpy(frame,to,6);memcpy(frame+6,net_mac,6);put16(frame+12,type);
    memcpy(frame+14,payload,n);
    size_t length=n+14u;while(length<60u)frame[length++]=0;
    net_tx[i].address=(uintptr_t)frame;net_tx[i].length=(uint16_t)length;
    net_tx[i].status=0;net_tx[i].command=0x0b;
    net_tx_at=(i+1u)%NET_TX;
    __asm__ volatile("":::"memory");net_regs[0x3818/4]=net_tx_at;
}
static size_t net_poll(void)
{
    unsigned i=net_rx_at;
    if(!(net_rx[i].status&1u))return 0;
    size_t n=net_rx[i].length;
    if(n>sizeof(net_frame))n=0;
    memcpy(net_frame,net_rx_data[i],n);
    net_rx[i].status=0;net_regs[0x2818/4]=i;
    net_rx_at=(i+1u)%NET_RX;
    return n;
}
static uint16_t net_checksum(const uint8_t *p,size_t n,uint32_t sum)
{
    for(size_t i=0;i+1<n;i+=2)sum+=get16(p+i);
    if(n&1)sum+=(uint32_t)p[n-1]<<8;
    while(sum>>16)sum=(sum&0xffffu)+(sum>>16);
    return (uint16_t)~sum;
}
static void ip_send(const uint8_t *mac,uint32_t to,uint8_t protocol,
                    const uint8_t *data,size_t n)
{
    static uint8_t p[1500];static uint16_t id;
    memset(p,0,20);p[0]=0x45;put16(p+2,n+20u);put16(p+4,++id);
    p[8]=64;p[9]=protocol;put32(p+12,net_ip);put32(p+16,to);
    put16(p+10,net_checksum(p,20,0));memcpy(p+20,data,n);
    net_send(mac,0x0800,p,n+20u);
}
static const uint8_t *ip_payload(size_t frame,uint8_t protocol,size_t *length)
{
    const uint8_t *ip=net_frame+14;
    if(frame<34u||get16(net_frame+12)!=0x0800u||ip[9]!=protocol)return 0;
    size_t header=(size_t)(ip[0]&15)*4u,total=get16(ip+2);
    if(header<20u||total<header||total>frame-14u||(get16(ip+6)&0x3fffu))return 0;
    if(net_ip&&get32(ip+16)!=net_ip)return 0;
    *length=total-header;return ip+header;
}
static void udp_send(const uint8_t *mac,uint32_t to,uint16_t from,uint16_t port,
                     const uint8_t *data,size_t n)
{
    static uint8_t p[600];
    put16(p,from);put16(p+2,port);put16(p+4,n+8u);put16(p+6,0);
    memcpy(p+8,data,n);ip_send(mac,to,17,p,n+8u);
}
static int arp_resolve(uint32_t ip,uint8_t *mac)
{
    static const uint8_t broadcast[6]={255,255,255,255,255,255};
    if(net_mask&&((ip^net_ip)&net_mask))ip=net_gateway;
    for(int attempt=0;attempt<4;++attempt){
        uint8_t request[28]={0,1,8,0,6,4};put16(request+6,1);
        memcpy(request+8,net_mac,6);put32(request+14,net_ip);put32(request+24,ip);
        net_send(broadcast,0x0806,request,sizeof(request));
        for(uint64_t end=net_ms()+800u;net_ms()<end;){
            size_t n=net_poll();
            if(n>=42u&&get16(net_frame+12)==0x0806u&&get16(net_frame+20)==2u&&
               get32(net_frame+28)==ip){memcpy(mac,net_frame+22,6);return 0;}
        }
    }
    return -1;
}
static int dhcp(void)
{
    static const uint8_t broadcast[6]={255,255,255,255,255,255};
    net_ip=0;
    net_dhcp_offers=0;net_dhcp_acks=0;net_dhcp_naks=0;
    net_frames_seen=0;net_udp68_seen=0;
    for(int attempt=0;attempt<6;++attempt){
        static uint8_t m[300];
        uint32_t xid=(uint32_t)net_tsc()^(uint32_t)attempt;
        uint32_t offered=0,server_id=0;
        uint32_t mask=0,gateway=0,dns=0;
        /* DISCOVER */
        memset(m,0,sizeof(m));m[0]=1;m[1]=1;m[2]=6;put32(m+4,xid);
        put16(m+10,0x8000);memcpy(m+28,net_mac,6);put32(m+236,0x63825363);
        size_t o=240;
        m[o++]=53;m[o++]=1;m[o++]=1;
        m[o++]=55;m[o++]=3;m[o++]=1;m[o++]=3;m[o++]=6;
        m[o++]=255;
        udp_send(broadcast,0xffffffffu,68,67,m,sizeof(m));
        int nak=0;
        for(uint64_t end=net_ms()+2000u;net_ms()<end&&!nak;){
            size_t n=0,frame=net_poll();
            const uint8_t *u=frame?ip_payload(frame,17,&n):0;
            if(frame)net_frames_seen++;
            if(u&&n>=8u&&get16(u+2)==68u)net_udp68_seen++;
            if(!u||n<249u||get16(u+2)!=68u||get32(u+12)!=xid)continue;
            const uint8_t *r=u+8;size_t size=n-8u;
            if(get32(r+236)!=0x63825363u)continue;
            uint8_t type=0;
            uint32_t p_mask=0,p_gw=0,p_dns=0,p_dns2=0,p_sid=0;
            for(size_t at=240;at+2u<=size&&r[at]!=255;){
                if(!r[at]){++at;continue;}
                size_t len=r[at+1];
                if(at+2u+len>size)break;
                if(r[at]==53&&len)type=r[at+2];
                if(r[at]==1&&len>=4)p_mask=get32(r+at+2);
                if(r[at]==3&&len>=4)p_gw=get32(r+at+2);
                if(r[at]==6&&len>=4){
                    p_dns=get32(r+at+2);
                    if(len>=8)p_dns2=get32(r+at+6);
                }
                if(r[at]==54&&len>=4)p_sid=get32(r+at+2);
                at+=2u+len;
            }
            if(type==2){
                net_dhcp_offers++;
                offered=get32(r+16);
                server_id=p_sid?p_sid:get32(r+20); /* option 54, else siaddr */
                if(p_mask)mask=p_mask;
                if(p_gw)gateway=p_gw;
                if(p_dns)dns=p_dns;
                if(!offered)continue;
                /* REQUEST: fresh packet echoing the requested IP and the
                   server id (VBox NAT DHCP ignores requests without them),
                   with ciaddr set to the offered address. */
                memset(m,0,sizeof(m));m[0]=1;m[1]=1;m[2]=6;put32(m+4,xid);
                put32(m+12,offered);
                put16(m+10,0x8000);memcpy(m+28,net_mac,6);put32(m+236,0x63825363);
                o=240;
                m[o++]=53;m[o++]=1;m[o++]=3;
                m[o++]=50;m[o++]=4;
                m[o++]=(uint8_t)(offered>>24);m[o++]=(uint8_t)(offered>>16);
                m[o++]=(uint8_t)(offered>>8);m[o++]=(uint8_t)offered;
                if(server_id){
                    m[o++]=54;m[o++]=4;
                    m[o++]=(uint8_t)(server_id>>24);m[o++]=(uint8_t)(server_id>>16);
                    m[o++]=(uint8_t)(server_id>>8);m[o++]=(uint8_t)server_id;
                }
                m[o++]=55;m[o++]=3;m[o++]=1;m[o++]=3;m[o++]=6;
                m[o++]=255;
                udp_send(broadcast,0xffffffffu,68,67,m,sizeof(m));
            }else if(type==5){
                net_dhcp_acks++;
                /* ACK: only now commit the lease parameters. */
                uint32_t yiaddr=get32(r+16);
                net_ip=yiaddr?yiaddr:offered;
                if(p_mask)mask=p_mask;
                if(p_gw)gateway=p_gw;
                if(p_dns)dns=p_dns;
                net_mask=mask;
                net_gateway=gateway;
                net_dns=dns;
                net_dns2=p_dns2;
                return net_ip?0:-1;
            }else if(type==6){
                net_dhcp_naks++;
                nak=1; /* NAK: rediscover on the next attempt */
            }
        }
    }
    return -1;
}
/* ---- DNS A-record resolution (resolver learned from DHCP) ---- */
static const uint8_t *dns_skip_name(const uint8_t *p,const uint8_t *end)
{
    while(p<end){
        uint8_t n=*p;
        if(!n)return p+1;
        if((n&0xc0u)==0xc0u)return p+2<=end?p+2:end;
        if((n&0xc0u)||p+1u+n>end)return end;
        p+=1u+n;
    }
    return end;
}
static int dns_parse_answers(const uint8_t *pkt,size_t len,uint16_t id,
                             uint32_t *ip_out,char *cname,size_t cname_cap)
{
    if(len<12u||get16(pkt)!=id)return 0;
    uint32_t qd=get16(pkt+4),an=get16(pkt+6);
    const uint8_t *p=pkt+12,*end=pkt+len;
    for(uint32_t i=0;i<qd;i++){
        p=dns_skip_name(p,end);
        if(p+4>end)return 0;
        p+=4;
    }
    for(uint32_t i=0;i<an;i++){
        p=dns_skip_name(p,end);
        if(p+10>end)return 0;
        uint16_t type=get16(p),rdlen=get16(p+8);
        const uint8_t *rdata=p+10;
        if(rdata+rdlen>end)return 0;
        if(type==1u&&rdlen==4u){*ip_out=get32(rdata);return 1;}
        if(type==5u&&cname){
            /* CNAME target: expand labels (compression inside rdata is
               possible but rare for targets; handle plain labels). */
            size_t at=0;
            const uint8_t *q=rdata;
            while(q<rdata+rdlen&&*q){
                if((*q&0xc0u)==0xc0u)break;
                uint8_t nl=*q++;
                if(q+nl>rdata+rdlen)break;
                if(at) { if(at+1<cname_cap)cname[at++]='.'; }
                for(uint8_t k=0;k<nl&&at+1<cname_cap;k++)cname[at++]=q[k];
                q+=nl;
            }
            cname[at]=0;
            if(at)return 2;
        }
        p=rdata+rdlen;
    }
    return 0;
}
/* Build a standard DNS A query. Returns length, or 0 on a bad name/buffer. */
static unsigned dns_build_query(const char *host,uint16_t id,uint8_t *query,unsigned cap)
{
    unsigned qlen=12;
    if(cap<18u)return 0;
    put16(query,(uint32_t)id);
    put16(query+2,0x0100); /* RD */
    put16(query+4,1);
    put16(query+6,0);
    put16(query+8,0);
    put16(query+10,0);
    for(const char *p=host;*p;){
        if(qlen+1u>=cap)return 0;
        unsigned lenpos=qlen++; /* reserve the label length byte */
        unsigned lablen=0;
        while(*p&&*p!='.'){
            char c=*p++;
            if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'))return 0;
            if(qlen+1u>=cap)return 0;
            query[qlen++]=(uint8_t)c;
            lablen++;
        }
        if(!lablen||lablen>63u)return 0;
        query[lenpos]=(uint8_t)lablen;
        if(*p=='.')p++;
    }
    if(qlen+5u>=cap)return 0;
    query[qlen++]=0; /* root label */
    put16(query+qlen,1);qlen+=2; /* QTYPE A */
    put16(query+qlen,1);qlen+=2; /* QCLASS IN */
    return qlen;
}
static int dns_query_once(const char *host,uint32_t ip,uint16_t id,
                          uint32_t *ip_out,char *cname,size_t cname_cap)
{
    uint8_t mac[6],query[300];
    net_dns_last_server=ip;
    if(arp_resolve(ip,mac)){net_dns_arpfail++;return 0;}
    unsigned qlen=dns_build_query(host,id,query,sizeof(query));
    if(!qlen)return 0;
    uint16_t from=(uint16_t)(49153u+(net_tsc()&0x3fffu));
    net_dns_queries++;
    udp_send(mac,ip,from,53,query,qlen);
    for(uint64_t until=net_ms()+2000u;net_ms()<until;){
        size_t n=0,frame=net_poll();
        const uint8_t *u=frame?ip_payload(frame,17,&n):0;
        if(!u||n<12u)continue;
        if(get16(u)!=53u||get16(u+2)!=from)continue;
        net_dns_replies++;
        int r=dns_parse_answers(u+8,n-8,id,ip_out,cname,cname_cap);
        if(r>0)net_dns_parsed++;
        if(r)return r;
    }
    return 0;
}
static uint32_t dotted_ip(const char *host); /* defined below */
/* Read up to two "nameserver A.B.C.D" lines from /etc/resolv.conf. */
static void dns_load_config(uint32_t *out,unsigned *count)
{
    static char rc[512];
    size_t size=0;
    *count=0;
    if(yn_rootfs_read("/etc/resolv.conf",rc,sizeof(rc)-1u,&size)!=0)return;
    rc[size]=0;
    for(char *p=rc;*p&&*count<2u;){
        if(!strncmp(p,"nameserver",10)&&(p[10]==' '||p[10]=='\t')){
            char *q=p+10;
            while(*q==' '||*q=='\t')q++;
            char iptext[32];
            unsigned n=0;
            while(*q&&*q!='\n'&&*q!='\r'&&*q!=' '&&*q!='\t'&&n+1u<sizeof(iptext))
                iptext[n++]=*q++;
            iptext[n]=0;
            uint32_t a=dotted_ip(iptext);
            if(a)out[(*count)++]=a;
        }
        while(*p&&*p!='\n')p++;
        if(*p=='\n')p++;
    }
}
static int dns_resolve(const char *host,uint32_t *ip_out)
{
    if(!host||!*host)return -1;
    /* Order: /etc/resolv.conf (up to 2, user-set e.g. Cloudflare), DHCP
       option 6 primary+secondary, gateway, VirtualBox's DNS proxy
       (10.0.2.3), then Cloudflare 1.1.1.1 / 1.0.0.1. */
    uint32_t configured[2];
    unsigned ncfg=0;
    dns_load_config(configured,&ncfg);
    uint32_t servers[8];
    unsigned nservers=0;
    uint32_t candidates[8]={
        ncfg>0?configured[0]:0, ncfg>1?configured[1]:0,
        net_dns, net_dns2, net_gateway, 0x0a000203u,
        0x01010101u, 0x01000001u};
    for(unsigned i=0;i<8u;i++){
        uint32_t s=candidates[i];
        if(!s)continue;
        int dup=0;
        for(unsigned j=0;j<nservers;j++)if(servers[j]==s)dup=1;
        if(!dup&&nservers<8u)servers[nservers++]=s;
    }
    char current[128],cname[128];
    size_t hl=strlen(host);
    if(hl>=sizeof(current))return -1;
    for(unsigned si=0;si<nservers;si++){
        memcpy(current,host,hl+1);
        for(int chase=0;chase<4;chase++){
            uint16_t id=(uint16_t)(net_tsc()&0xffffu);
            cname[0]=0;
            int r=dns_query_once(current,servers[si],id,ip_out,cname,sizeof(cname));
            if(r==1)return 0;
            if(r==2&&cname[0]){memcpy(current,cname,strlen(cname)+1);continue;}
            break; /* this server failed; try the next one */
        }
    }
    return -1;
}
static uint32_t dotted_ip(const char *host)
{
    uint32_t ip=0,part=0;int dots=0,digits=0;
    for(const char *p=host;;++p){
        if(*p>='0'&&*p<='9'){part=part*10u+(uint32_t)(*p-'0');++digits;}
        else if((*p=='.'||!*p)&&digits&&part<256u){
            ip=(ip<<8)|part;part=0;digits=0;if(!*p)break;++dots;
        }else return 0;
    }
    return dots==3?ip:0;
}
static struct {uint32_t ip,seq,ack;uint16_t port,local;uint8_t mac[6];} net_tcp;
static void tcp_send(uint8_t flags,const char *data,size_t n)
{
    static uint8_t p[1400];memset(p,0,24);
    put16(p,net_tcp.local);put16(p+2,net_tcp.port);
    put32(p+4,net_tcp.seq);put32(p+8,net_tcp.ack);
    size_t header=(flags&2u)?24u:20u;p[12]=(uint8_t)(header<<2);p[13]=flags;put16(p+14,8192);
    if(flags&2u){p[20]=2;p[21]=4;put16(p+22,1460);}
    if(n)memcpy(p+header,data,n);
    uint32_t pseudo=(net_ip>>16)+(net_ip&0xffffu)+(net_tcp.ip>>16)+(net_tcp.ip&0xffffu)+6u+(uint32_t)(header+n);
    put16(p+16,net_checksum(p,header+n,pseudo));ip_send(net_tcp.mac,net_tcp.ip,6,p,header+n);
}
static long http_get(const char *url,const uint8_t **body)
{
    static char host[200],request[600],reply[NET_MAX+4096];
    if(!net_regs)return -1;
    if(!net_ip&&dhcp())return -2;
    if(strncmp(url,"http://",7))return -3;
    const char *path=url+7,*slash=path;
    while(*slash&&*slash!='/'&&*slash!=':'&&slash-path<(int)sizeof(host)-1)++slash;
    size_t host_n=(size_t)(slash-path);if(!host_n||host_n>=sizeof(host))return -3;
    memcpy(host,path,host_n);host[host_n]=0;
    uint32_t port=80;
    if(*slash==':'){++slash;port=0;while(*slash>='0'&&*slash<='9')port=port*10u+(uint32_t)(*slash++-'0');}
    if(*slash&&*slash!='/')return -3;
    net_tcp.ip=dotted_ip(host);
    if(!net_tcp.ip&&dns_resolve(host,&net_tcp.ip))return -4;
    net_tcp.port=(uint16_t)port;
    net_tcp.local=(uint16_t)(49152u+(net_tsc()&0x3fffu));
    net_tcp.seq=(uint32_t)net_tsc();
    net_tcp.ack=0;
    if(arp_resolve(net_tcp.ip,net_tcp.mac))return -5;
    int open=0;
    for(int attempt=0;attempt<4&&!open;++attempt){
        tcp_send(2u,0,0);
        for(uint64_t end=net_ms()+2000u;net_ms()<end;){
            size_t n=0,frame=net_poll();const uint8_t *segment=frame?ip_payload(frame,6,&n):0;
            if(!segment||n<20u||(segment[13]&4u))continue;
            if((segment[13]&0x12u)==0x12u&&get32(segment+8)==net_tcp.seq+1u){
                net_tcp.ack=get32(segment+4)+1u;++net_tcp.seq;open=1;break;
            }
        }
    }
    if(!open)return -5;
    char *r=request;*r=0;
    r+=strlen(strcpy(r,"GET "));r+=strlen(strcpy(r,*slash?slash:"/"));
    r+=strlen(strcpy(r," HTTP/1.0\r\nHost: "));r+=strlen(strcpy(r,host));
    r+=strlen(strcpy(r,"\r\nUser-Agent: fetin\r\nConnection: close\r\n\r\n"));
    size_t request_n=(size_t)(r-request),got=0;
    tcp_send(0x18,request,request_n);tcp_send(0x18,request,request_n);
    for(uint64_t idle=net_ms();net_ms()-idle<10000u;){
        size_t n=0,frame=net_poll();const uint8_t *segment=frame?ip_payload(frame,6,&n):0;
        if(!segment||n<20u)continue;
        size_t header=(size_t)(segment[12]>>4)*4u;if(header>n)continue;
        size_t len=n-header;if(segment[13]&1u){++net_tcp.ack;break;}
        if(get32(segment+4)==net_tcp.ack&&got+len<sizeof(reply)){
            memcpy(reply+got,segment+header,len);got+=len;net_tcp.ack+=(uint32_t)len;idle=net_ms();
        }
        tcp_send(0x10,0,0);
    }
    if(got<12u||strncmp(reply,"HTTP/1.",7))return -6;
    int status=(reply[9]-'0')*100+(reply[10]-'0')*10+(reply[11]-'0');
    if(status!=200)return -status;
    size_t start=0;
    for(size_t i=0;i+3u<got;++i)
        if(reply[i]=='\r'&&reply[i+1]=='\n'&&reply[i+2]=='\r'&&reply[i+3]=='\n'){start=i+4u;break;}
    if(!start||got-start>NET_MAX)return -6;
    *body=(const uint8_t *)(reply+start);
    return (long)(got-start);
}
static long https_get(const char *url,const uint8_t **body_out); /* tls64.h */
static long net_download(const char *url,const char *path)
{
    const uint8_t *body=0;
    long n=!strncmp(url,"https://",8)?https_get(url,&body):http_get(url,&body);
    if(n<0)return n;
    return yn_rootfs_write(path,body,(size_t)n)?-7:n;
}
#endif
