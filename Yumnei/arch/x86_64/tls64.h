/* TLS 1.2 client for fetin/ypt HTTPS downloads.
   Suites negotiated: ECDHE-RSA-AES128-GCM-SHA256 / AES256-GCM-SHA256 with
   P-256 ECDHE and RSA/SHA-256 signatures only. Certificates are verified
   against /ess/share/ca-certificates/yumnei-ca-bundle.pem (PEM bundle
   shipped in the rootfs) including hostname (SAN) and validity dates.
   Included once by kernel64.c after net64.h/accounts64.h/tls_crypto.h. */
#ifndef YUMNEI_TLS64_H
#define YUMNEI_TLS64_H
#include "tls_crypto.h"
#include "tls_x509.h"

#define TLS_ERR_HANDSHAKE (-101)
#define TLS_ERR_CERT (-102)
#define TLS_MAX_RECORD 18432u
#define TLS_TRANSCRIPT_MAX 32768u

static uint8_t tls_transcript[TLS_TRANSCRIPT_MAX];
static unsigned tls_transcript_len;
static uint8_t tls_hs_rx[16384];
static unsigned tls_hs_rx_len;
static uint8_t tls_recbuf[TLS_MAX_RECORD];
static uint8_t tls_txmsg[2048];
static uint8_t tls_reply[NET_MAX+4096];
static uint8_t tls_client_random[32],tls_server_random[32];
static uint8_t tls_master[48];
static uint8_t tls_client_key[32],tls_server_key[32];
static uint8_t tls_client_iv[4],tls_server_iv[4];
static unsigned tls_keylen=16;
static uint8_t tls_cipher_hi=0xc0,tls_cipher_lo=0x2f;
static int tls_send_enc,tls_recv_enc;
static uint64_t tls_client_seq,tls_server_seq;
static struct tls_cert tls_certs[8];
static unsigned tls_ncerts;

/* ---- TCP stream over the existing e1000/TCP state ---- */
static uint8_t tls_rxbuf[8192];
static unsigned tls_rxlen,tls_rxpos;
static int tls_tcp_eof;
static int tls_tcp_fill(void){
    if(tls_tcp_eof&&(tls_rxlen==tls_rxpos))return -2;
    for(uint64_t idle=net_ms();net_ms()-idle<10000u;){
        size_t n=0,frame=net_poll();
        const uint8_t *seg=frame?ip_payload(frame,6,&n):0;
        if(!seg)continue;
        uint8_t flags=seg[13];
        if(flags&4u)return -2; /* RST */
        size_t header=(size_t)(seg[12]>>4)*4u;
        if(header>n)continue;
        size_t plen=n-header;
        if(plen&&get32(seg+4)==net_tcp.ack){
            if(plen>sizeof(tls_rxbuf)){
                idle=net_ms();
                continue;
            }
            memcpy(tls_rxbuf,seg+header,plen);
            tls_rxlen=(unsigned)plen;
            tls_rxpos=0;
            net_tcp.ack+=(uint32_t)plen;
            if(flags&1u)tls_tcp_eof=1;
            return (int)plen;
        }
        if((flags&1u)&&!plen)tls_tcp_eof=1;
        idle=net_ms();
    }
    return -1;
}
static int tls_tcp_read(uint8_t *buf,unsigned want){
    if(tls_rxpos>=tls_rxlen){
        int r=tls_tcp_fill();
        if(r<=0)return r==-2?0:-1;
    }
    unsigned avail=tls_rxlen-tls_rxpos;
    unsigned take=avail<want?avail:want;
    memcpy(buf,tls_rxbuf+tls_rxpos,take);
    tls_rxpos+=take;
    return (int)take;
}
static int tls_tcp_read_exact(uint8_t *buf,unsigned len){
    unsigned got=0;
    while(got<len){
        int r=tls_tcp_read(buf+got,len-got);
        if(r<=0)return r==0?-2:-1;
        got+=(unsigned)r;
    }
    return 0;
}
static int tls_tcp_write_all(const uint8_t *buf,unsigned len){
    unsigned off=0;
    while(off<len){
        unsigned chunk=len-off<1400u?len-off:1400u;
        tcp_send(0x18u,buf+off,chunk);
        net_tcp.seq+=chunk;
        off+=chunk;
    }
    return 0;
}
static int tls_tcp_connect(uint32_t ip,uint16_t port){
    net_tcp.ip=ip;
    net_tcp.port=port;
    net_tcp.local=(uint16_t)(49152u+(net_tsc()&0x3fffu));
    net_tcp.seq=(uint32_t)net_tsc();
    net_tcp.ack=0;
    tls_rxlen=tls_rxpos=0;
    tls_tcp_eof=0;
    int open=0;
    for(int attempt=0;attempt<4&&!open;attempt++){
        tcp_send(2u,NULL,0);
        for(uint64_t end=net_ms()+2000u;net_ms()<end;){
            size_t n=0,frame=net_poll();
            const uint8_t *seg=frame?ip_payload(frame,6,&n):0;
            if(!seg||n<20u||(seg[13]&4u))continue;
            if((seg[13]&0x12u)==0x12u&&get32(seg+8)==net_tcp.seq+1u){
                net_tcp.ack=get32(seg+4)+1u;
                net_tcp.seq++;
                open=1;
                break;
            }
        }
    }
    if(!open)return -1;
    tcp_send(0x10u,NULL,0);
    return 0;
}
static void tls_tcp_close(void){
    tcp_send(0x11u,NULL,0);
}

/* ---- TLS records ---- */
static void tls_put16(uint8_t *p,uint32_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static void tls_put24(uint8_t *p,uint32_t v){p[0]=(uint8_t)(v>>16);p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)v;}
static uint32_t tls_get16(const uint8_t *p){return ((uint32_t)p[0]<<8)|p[1];}
static uint32_t tls_get24(const uint8_t *p){return ((uint32_t)p[0]<<16)|((uint32_t)p[1]<<8)|p[2];}
static int tls_send_record(uint8_t type,const uint8_t *data,unsigned len){
    static uint8_t wire[TLS_MAX_RECORD+64];
    uint8_t hdr[5];
    hdr[0]=type;hdr[1]=0x03;hdr[2]=0x03;
    if(tls_send_enc){
        uint8_t nonce[12],aad[13],tag[16];
        memcpy(nonce,tls_client_iv,4);
        for(unsigned i=0;i<8;i++)nonce[4+i]=(uint8_t)(tls_client_seq>>(56u-8u*i));
        for(unsigned i=0;i<8;i++)aad[i]=(uint8_t)(tls_client_seq>>(56u-8u*i));
        aad[8]=type;aad[9]=0x03;aad[10]=0x03;
        aad[11]=(uint8_t)(len>>8);aad[12]=(uint8_t)len;
        if(tls_gcm_crypt(tls_client_key,tls_keylen,nonce,aad,sizeof(aad),
                         data,len,wire+5,NULL,tag,1)!=0)return -1;
        memcpy(wire+5+len,tag,16);
        tls_put16(hdr+3,(uint32_t)len+16u);
        tls_client_seq++;
        if(tls_tcp_write_all(hdr,5)!=0)return -1;
        return tls_tcp_write_all(wire+5,len+16u);
    }
    tls_put16(hdr+3,len);
    if(tls_tcp_write_all(hdr,5)!=0)return -1;
    return tls_tcp_write_all(data,len);
}
/* Returns 0 ok (type/len set), 1 = CCS received, 2 = EOF, -1 error. */
static int tls_recv_record(uint8_t *type_out,uint8_t *buf,unsigned cap,unsigned *len_out){
    uint8_t hdr[5];
    int r=tls_tcp_read_exact(hdr,5);
    if(r)return r==-2?2:-1;
    unsigned len=tls_get16(hdr+3);
    *type_out=hdr[0];
    if(hdr[0]==20u){
        uint8_t body[64];
        if(len>sizeof(body)||tls_tcp_read_exact(body,len)!=0)return -1;
        tls_recv_enc=1;
        tls_server_seq=0;
        return 1;
    }
    if(len>TLS_MAX_RECORD)return -1;
    if(tls_recv_enc){
        if(len<16u)return -1;
        static uint8_t ct[TLS_MAX_RECORD];
        if(tls_tcp_read_exact(ct,len)!=0)return -1;
        uint8_t nonce[12],aad[13];
        memcpy(nonce,tls_server_iv,4);
        for(unsigned i=0;i<8;i++)nonce[4+i]=(uint8_t)(tls_server_seq>>(56u-8u*i));
        for(unsigned i=0;i<8;i++)aad[i]=(uint8_t)(tls_server_seq>>(56u-8u*i));
        aad[8]=hdr[0];aad[9]=hdr[1];aad[10]=hdr[2];
        aad[11]=(uint8_t)((len-16u)>>8);aad[12]=(uint8_t)(len-16u);
        unsigned plen=len-16u;
        if(plen>cap)return -1;
        if(tls_gcm_crypt(tls_server_key,tls_keylen,nonce,aad,sizeof(aad),
                         ct,plen,buf,ct+plen,NULL,0)!=0)return -1;
        tls_server_seq++;
        *len_out=plen;
        return 0;
    }
    if(len>cap)return -1;
    if(tls_tcp_read_exact(buf,len)!=0)return -1;
    *len_out=len;
    return 0;
}
static void tls_transcript_add_raw(const uint8_t *data,unsigned len){
    if(tls_transcript_len+len<=sizeof(tls_transcript)){
        memcpy(tls_transcript+tls_transcript_len,data,len);
        tls_transcript_len+=len;
    }
}
static void tls_transcript_add(uint8_t type,const uint8_t *body,unsigned len){
    uint8_t hdr[4];
    hdr[0]=type;
    tls_put24(hdr+1,len);
    tls_transcript_add_raw(hdr,4);
    tls_transcript_add_raw(body,len);
}
static int tls_send_hs(uint8_t type,const uint8_t *body,unsigned len){
    if(4u+len>sizeof(tls_txmsg))return -1;
    tls_txmsg[0]=type;
    tls_put24(tls_txmsg+1,len);
    if(len)memcpy(tls_txmsg+4,body,len);
    tls_transcript_add(type,body,len);
    return tls_send_record(22,tls_txmsg,4u+len);
}
/* Read one handshake message into buf (body only). Returns 0 ok,
   1 if a ChangeCipherSpec was consumed instead, 2 EOF, -1 error. */
static int tls_hs_read_msg(uint8_t *type_out,uint8_t *buf,unsigned cap,unsigned *len_out){
    for(;;){
        if(tls_hs_rx_len>=4u){
            unsigned mlen=tls_get24(tls_hs_rx+1);
            if(tls_hs_rx_len>=4u+mlen){
                if(mlen>cap)return -1;
                *type_out=tls_hs_rx[0];
                if(mlen)memcpy(buf,tls_hs_rx+4,mlen);
                *len_out=mlen;
                unsigned rest=tls_hs_rx_len-(4u+mlen);
                for(unsigned i=0;i<rest;i++)tls_hs_rx[i]=tls_hs_rx[4u+mlen+i];
                tls_hs_rx_len=rest;
                return 0;
            }
        }
        uint8_t rectype;
        unsigned rlen;
        /* A large static record buffer is required for Certificate. */
        static uint8_t rec[TLS_MAX_RECORD];
        int r=tls_recv_record(&rectype,rec,sizeof(rec),&rlen);
        if(r==1)return 1; /* CCS */
        if(r==2)return 2;
        if(r<0)return -1;
        if(rectype==21u)return rlen>=1&&rec[rlen-1]==0?2:-1;
        if(rectype!=22u)return -1;
        if(tls_hs_rx_len+rlen>sizeof(tls_hs_rx))return -1;
        memcpy(tls_hs_rx+tls_hs_rx_len,rec,rlen);
        tls_hs_rx_len+=rlen;
    }
}

/* ---- CA bundle ---- */
static uint8_t tls_ca_bundle[262144];
static unsigned tls_ca_len;
static int tls_ca_loaded;
static int tls_load_ca_bundle(void){
    if(tls_ca_loaded)return tls_ca_len?0:-1;
    tls_ca_loaded=1;
    size_t size=0;
    if(yn_rootfs_read("/ess/share/ca-certificates/yumnei-ca-bundle.pem",
                      tls_ca_bundle,sizeof(tls_ca_bundle)-1u,&size)==0||
       yn_rootfs_read("/etc/ssl/certs/ca-certificates.crt",
                      tls_ca_bundle,sizeof(tls_ca_bundle)-1u,&size)==0){
        tls_ca_len=(unsigned)size;
        tls_ca_bundle[tls_ca_len]=0;
        return 0;
    }
    return -1;
}
/* Decode the next PEM certificate block at *cursor. Returns 1 got,
   0 no more blocks, -1 decode overflow. */
static int tls_next_bundle_cert(const char **cursor,uint8_t *der,unsigned cap,unsigned *der_len){
    const char *begin=strstr(*cursor,"-----BEGIN CERTIFICATE-----");
    if(!begin)return 0;
    const char *end=strstr(begin,"-----END CERTIFICATE-----");
    if(!end)return 0;
    const char *p=begin+strlen("-----BEGIN CERTIFICATE-----");
    if(tls_b64_decode_block(p,(unsigned)(end-p),der,cap,der_len)!=0){
        *cursor=end+25;
        return -1;
    }
    *cursor=end+25;
    return 1;
}
static int tls_bundle_contains(const uint8_t *der,unsigned len){
    static uint8_t scratch[8192];
    if(tls_load_ca_bundle()!=0)return 0;
    const char *cursor=(const char *)tls_ca_bundle;
    unsigned have=0;
    while(tls_next_bundle_cert(&cursor,scratch,sizeof(scratch),&have)==1){
        if(have==len&&memcmp(scratch,der,len)==0)return 1;
    }
    return 0;
}
static int tls_bundle_lookup_issuer(const uint8_t *issuer_der,unsigned issuer_len,
                                    uint8_t *mod_out,unsigned *mod_len_out,
                                    uint64_t *exp_out,const uint8_t *sig_tbs,
                                    unsigned tbs_len,const uint8_t *sig,unsigned sig_len){
    static uint8_t scratch[8192];
    static struct tls_cert cert;
    if(tls_load_ca_bundle()!=0)return 0;
    const char *cursor=(const char *)tls_ca_bundle;
    unsigned have=0;
    while(tls_next_bundle_cert(&cursor,scratch,sizeof(scratch),&have)==1){
        if(tls_x509_parse(scratch,have,&cert)!=0)continue;
        if(cert.subject_len!=issuer_len||memcmp(cert.subject,issuer_der,issuer_len)!=0)continue;
        uint8_t digest[32];
        sha256(sig_tbs,tbs_len,digest);
        if(tls_rsa_sha256_verify(cert.modulus,cert.modulus_len,cert.exponent,
                                 sig,sig_len,digest)==0){
            if(cert.modulus_len>512)return 0;
            memcpy(mod_out,cert.modulus,cert.modulus_len);
            *mod_len_out=cert.modulus_len;
            *exp_out=cert.exponent;
            return 1;
        }
    }
    return 0;
}
static int tls_verify_chain(const char *hostname){
    if(tls_load_ca_bundle()!=0)return TLS_ERR_CERT;
    const struct tls_cert *leaf=&tls_certs[0];
    if(!tls_hostname_matches(hostname,leaf))return TLS_ERR_CERT;
    uint64_t now=0;
    if(tls_rtc_unix(&now)==0){
        if(now<leaf->not_before||now>leaf->not_after)return TLS_ERR_CERT;
    }
    const struct tls_cert *cur=leaf;
    for(unsigned depth=0;depth<8;depth++){
        if(tls_bundle_contains(cur->der,cur->der_len))return 0;
        const struct tls_cert *issuer=NULL;
        for(unsigned i=0;i<tls_ncerts;i++){
            const struct tls_cert *c=&tls_certs[i];
            if(c->subject_len==cur->issuer_len&&
               memcmp(c->subject,cur->issuer,cur->issuer_len)==0&&
               tls_cert_verify_sig(cur,c)==0){issuer=c;break;}
        }
        if(issuer){
            if(issuer==cur)return TLS_ERR_CERT; /* self-signed, not a root */
            cur=issuer;
            continue;
        }
        static uint8_t modbuf[512];
        unsigned modlen=0;
        uint64_t exp=0;
        if(tls_bundle_lookup_issuer(cur->issuer,cur->issuer_len,modbuf,&modlen,&exp,
                                    cur->tbs,cur->tbs_len,cur->signature,
                                    cur->signature_len))
            return 0;
        return TLS_ERR_CERT;
    }
    return TLS_ERR_CERT;
}

/* ---- handshake ---- */
static int tls_expect_hs(uint8_t want,uint8_t *buf,unsigned cap,unsigned *len){
    uint8_t type=0;
    int r=tls_hs_read_msg(&type,buf,cap,len);
    if(r!=0||type!=want)return -1;
    tls_transcript_add(type,buf,*len);
    return 0;
}
static int tls_handshake(uint32_t ip,uint16_t port,const char *host){
    static uint8_t hsmsg[16384];
    tls_transcript_len=0;
    tls_hs_rx_len=0;
    tls_send_enc=0;
    tls_recv_enc=0;
    tls_client_seq=0;
    tls_server_seq=0;
    tls_ncerts=0;
    if(tls_tcp_connect(ip,port)!=0)return TLS_ERR_HANDSHAKE;
    /* randomness from TSC + clock */
    {
        uint32_t lo,hi;
        __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
        uint8_t seed[32];
        memcpy(seed,&lo,4);memcpy(seed+4,&hi,4);
        uint64_t ms=net_ms();
        memcpy(seed+8,&ms,8);
        memcpy(seed+16,host,strlen(host)<16?strlen(host):16);
        sha256(seed,sizeof(seed),tls_client_random);
    }
    /* ClientHello */
    {
        uint8_t body[512];
        unsigned at=0;
        body[at++]=0x03;body[at++]=0x03;
        memcpy(body+at,tls_client_random,32);at+=32;
        body[at++]=0; /* no session id */
        tls_put16(body+at,4);at+=2;
        body[at++]=0xc0;body[at++]=0x2f;
        body[at++]=0xc0;body[at++]=0x30;
        body[at++]=1;body[at++]=0; /* null compression */
        unsigned ext_at=at;
        tls_put16(body+at,0);at+=2; /* ext total placeholder */
        unsigned ext_start=at;
        /* server_name */
        unsigned hostlen=(unsigned)strlen(host);
        tls_put16(body+at,0);at+=2;
        tls_put16(body+at,(uint32_t)hostlen+3u);at+=2;
        tls_put16(body+at,(uint32_t)hostlen+3u);at+=2;
        body[at++]=0;
        tls_put16(body+at,hostlen);at+=2;
        memcpy(body+at,host,hostlen);at+=hostlen;
        /* supported_groups: secp256r1 */
        tls_put16(body+at,10);at+=2;
        tls_put16(body+at,4);at+=2;
        tls_put16(body+at,2);at+=2;
        tls_put16(body+at,23);at+=2;
        /* ec_point_formats: uncompressed only */
        tls_put16(body+at,11);at+=2;
        tls_put16(body+at,2);at+=2;
        body[at++]=1;body[at++]=0;
        /* signature_algorithms: rsa_pkcs1_sha256 */
        tls_put16(body+at,13);at+=2;
        tls_put16(body+at,4);at+=2;
        tls_put16(body+at,2);at+=2;
        tls_put16(body+at,0x0401);at+=2;
        tls_put16(body+ext_at,at-ext_start);
        if(tls_send_hs(1,body,at)!=0)return TLS_ERR_HANDSHAKE;
    }
    /* ServerHello */
    unsigned hlen=0;
    if(tls_expect_hs(2,hsmsg,sizeof(hsmsg),&hlen)!=0)return TLS_ERR_HANDSHAKE;
    static uint8_t server_pub_prop[65];
    {
        unsigned at=0;
        if(hlen<38)return TLS_ERR_HANDSHAKE;
        at+=2;
        memcpy(tls_server_random,hsmsg+at,32);at+=32;
        unsigned sidlen=hsmsg[at++];
        at+=sidlen;
        if(at+3>hlen)return TLS_ERR_HANDSHAKE;
        uint32_t cipher=tls_get16(hsmsg+at);at+=2;
        if(cipher!=0xc02fu&&cipher!=0xc030u)return TLS_ERR_HANDSHAKE;
        tls_cipher_hi=(uint8_t)(cipher>>8);
        tls_cipher_lo=(uint8_t)cipher;
        tls_keylen=cipher==0xc030u?32:16;
        at++; /* compression */
        if(at+2<=hlen){
            unsigned extlen=tls_get16(hsmsg+at);at+=2;
            unsigned ext_end=at+extlen;
            if(ext_end>hlen)ext_end=hlen;
            while(at+4<=ext_end){
                unsigned etype=tls_get16(hsmsg+at),elen=tls_get16(hsmsg+at+2);
                at+=4;
                if(etype==10u&&elen>=2u){
                    if(tls_get16(hsmsg+at+2)!=23u)return TLS_ERR_HANDSHAKE;
                }
                at+=elen;
            }
        }
    }
    /* Certificate */
    if(tls_expect_hs(11,hsmsg,sizeof(hsmsg),&hlen)!=0)return TLS_ERR_HANDSHAKE;
    {
        if(hlen<3)return TLS_ERR_HANDSHAKE;
        unsigned total=tls_get24(hsmsg);
        unsigned at=3;
        tls_ncerts=0;
        while(at+3<=total&&at+3<=hlen&&tls_ncerts<8u){
            unsigned clen=tls_get24(hsmsg+at);at+=3;
            if(at+clen>hlen)return TLS_ERR_HANDSHAKE;
            if(tls_x509_parse(hsmsg+at,clen,&tls_certs[tls_ncerts])==0)tls_ncerts++;
            else if(tls_ncerts==0)return TLS_ERR_CERT;
            at+=clen;
        }
        if(!tls_ncerts)return TLS_ERR_CERT;
    }
    /* ServerKeyExchange */
    if(tls_expect_hs(12,hsmsg,sizeof(hsmsg),&hlen)!=0)return TLS_ERR_HANDSHAKE;
    {
        if(hlen<3u+3u+3u)return TLS_ERR_HANDSHAKE;
        unsigned at=0;
        uint8_t curve_type=hsmsg[at++];
        unsigned group=tls_get16(hsmsg+at);at+=2;
        unsigned publen=hsmsg[at++];
        if(curve_type!=3u||group!=23u||publen!=65u||at+publen+4>hlen)
            return TLS_ERR_HANDSHAKE;
        memcpy(server_pub_prop,hsmsg+at,65);
        unsigned params_at=0;
        unsigned params_len=1u+2u+1u+publen;
        at+=publen;
        unsigned sigalg=tls_get16(hsmsg+at);at+=2;
        if(sigalg!=0x0401u)return TLS_ERR_HANDSHAKE;
        unsigned siglen=tls_get16(hsmsg+at);at+=2;
        if(at+siglen>hlen)return TLS_ERR_HANDSHAKE;
        /* verify over cr||sr||params with the leaf key */
        static uint8_t signed_data[64+256];
        memcpy(signed_data,tls_client_random,32);
        memcpy(signed_data+32,tls_server_random,32);
        memcpy(signed_data+64,hsmsg+params_at,params_len);
        uint8_t digest[32];
        sha256(signed_data,64+params_len,digest);
        if(tls_rsa_sha256_verify(tls_certs[0].modulus,tls_certs[0].modulus_len,
                                 tls_certs[0].exponent,hsmsg+at,siglen,digest)!=0)
            return TLS_ERR_CERT;
    }
    /* ServerHelloDone */
    if(tls_expect_hs(14,hsmsg,sizeof(hsmsg),&hlen)!=0)return TLS_ERR_HANDSHAKE;
    /* Verify the chain before spending crypto on key exchange. */
    {
        int vr=tls_verify_chain(host);
        if(vr)return vr;
    }
    /* Client ephemeral ECDHE key material. */
    static uint8_t privkey[32];
    static uint8_t pubkey[65];
    {
        static const uint8_t curve_n[32]={
            0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x00,0xff,0xff,0xff,0xff,
            0xff,0xff,0xff,0xff,0xbc,0xe6,0xfa,0xad,0xa7,0x17,0x9e,0x84,
            0xf3,0xb9,0xca,0xc2,0xfc,0x63,0x25,0x51};
        fe256 ncurve,cand;
        fe_from_be(curve_n,&ncurve);
        for(unsigned attempt=0;;attempt++){
            uint32_t lo,hi;
            __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
            uint8_t seed[80];
            memcpy(seed,&lo,4);memcpy(seed+4,&hi,4);
            memcpy(seed+8,tls_client_random,32);
            memcpy(seed+40,tls_server_random,32);
            seed[72]=(uint8_t)attempt;
            uint64_t ms=net_ms();
            memcpy(seed+73,&ms,7);
            sha256(seed,sizeof(seed),privkey);
            fe_from_be(privkey,&cand);
            if(!fe_iszero(&cand)&&fe_cmp(&cand,&ncurve)<0)break;
            if(attempt>1000u)return TLS_ERR_HANDSHAKE;
        }
    }
    if(tls_ecdh_public(privkey,pubkey)!=0)return TLS_ERR_HANDSHAKE;
    {
        static uint8_t shared[32];
        if(tls_ecdh_shared(privkey,server_pub_prop,shared)!=0)return TLS_ERR_HANDSHAKE;
        uint8_t seed[64];
        memcpy(seed,tls_client_random,32);
        memcpy(seed+32,tls_server_random,32);
        tls_prf(shared,32,"master secret",seed,64,tls_master,48);
        uint8_t kb[80];
        memcpy(seed,tls_server_random,32);
        memcpy(seed+32,tls_client_random,32);
        unsigned need=2u*tls_keylen+8u;
        tls_prf(tls_master,48,"key expansion",seed,64,kb,need);
        memcpy(tls_client_key,kb,tls_keylen);
        memcpy(tls_server_key,kb+tls_keylen,tls_keylen);
        memcpy(tls_client_iv,kb+2u*tls_keylen,4);
        memcpy(tls_server_iv,kb+2u*tls_keylen+4u,4);
    }
    /* Read server CCS + Finished (transcript has no client CKE yet). */
    {
        int got_ccs=0;
        for(;;){
            uint8_t type=0;
            unsigned flen=0;
            int r=tls_hs_read_msg(&type,hsmsg,sizeof(hsmsg),&flen);
            if(r==1){got_ccs=1;continue;}
            if(r!=0||type!=20u||flen!=12u)return TLS_ERR_HANDSHAKE;
            if(!got_ccs)return TLS_ERR_HANDSHAKE;
            uint8_t thash[32],expect[12];
            sha256(tls_transcript,tls_transcript_len,thash);
            tls_prf(tls_master,48,"server finished",thash,32,expect,12);
            if(memcmp(expect,hsmsg,12)!=0)return TLS_ERR_HANDSHAKE;
            tls_transcript_add(type,hsmsg,flen);
            break;
        }
    }
    /* ClientKeyExchange, CCS, Finished. */
    if(tls_send_hs(16,pubkey,65)!=0)return TLS_ERR_HANDSHAKE;
    {
        uint8_t ccs[1]={1};
        if(tls_send_record(20,ccs,1)!=0)return TLS_ERR_HANDSHAKE;
    }
    tls_send_enc=1;
    tls_client_seq=0;
    {
        uint8_t thash[32],fin[12];
        sha256(tls_transcript,tls_transcript_len,thash);
        tls_prf(tls_master,48,"client finished",thash,32,fin,12);
        tls_txmsg[0]=20;
        tls_put24(tls_txmsg+1,12);
        memcpy(tls_txmsg+4,fin,12);
        if(tls_send_record(22,tls_txmsg,16)!=0)return TLS_ERR_HANDSHAKE;
        tls_transcript_add(20,fin,12);
    }
    return 0;
}

/* ---- application data / HTTPS GET ---- */
static int tls_send_app(const uint8_t *data,unsigned len){
    while(len){
        unsigned chunk=len<8192u?len:8192u;
        if(tls_send_record(23,data,chunk)!=0)return -1;
        data+=chunk;
        len-=chunk;
    }
    return 0;
}
/* Returns bytes copied (>0), 0 on clean EOF, -1 on error. */
static int tls_recv_app(uint8_t *buf,unsigned cap,unsigned *len_out){
    unsigned total=0;
    for(;;){
        uint8_t rectype=0;
        unsigned rlen=0;
        int r=tls_recv_record(&rectype,tls_recbuf,sizeof(tls_recbuf),&rlen);
        if(r==2)return total?0:0; /* TCP EOF */
        if(r!=0)return -1;
        if(rectype==21u){
            if(rlen>=2u&&tls_recbuf[1]==0)return 0; /* close_notify */
            return -1;
        }
        if(rectype==20u)continue; /* CCS already handled in record layer */
        if(rectype!=23u)return -1;
        if(rlen>cap-total)return -3;
        memcpy(buf+total,tls_recbuf,rlen);
        total+=rlen;
        return (int)total;
    }
}
static long https_get(const char *url,const uint8_t **body_out){
    if(!net_regs)return -1;
    if(strncmp(url,"https://",8))return -3;
    if(!net_ip&&dhcp())return -2;
    const char *p=url+8;
    static char host[128];
    unsigned hostlen=0;
    while(*p&&*p!='/'&&*p!=':'&&hostlen+1u<sizeof(host))host[hostlen++]=*p++;
    host[hostlen]=0;
    if(!hostlen)return -3;
    uint16_t port=443;
    if(*p==':'){
        p++;
        port=0;
        while(*p>='0'&&*p<='9')port=(uint16_t)(port*10u+(unsigned)(*p++-'0'));
        if(!port)return -3;
    }
    const char *path=*p=='/'?p:"/";
    uint32_t ip=dotted_ip(host);
    if(!ip&&dns_resolve(host,&ip))return -4;
    int hr=tls_handshake(ip,port,host);
    if(hr)return hr;
    static char request[1024];
    int rlen=0;
    const char *parts[6];
    unsigned plen=(unsigned)strlen(path);
    if(plen+hostlen+64u>sizeof(request)){tls_tcp_close();return -3;}
    memcpy(request,"GET ",4);rlen+=4;
    memcpy(request+rlen,path,plen);rlen+=(int)plen;
    memcpy(request+rlen," HTTP/1.0\r\nHost: ",18);rlen+=18;
    memcpy(request+rlen,host,hostlen);rlen+=(int)hostlen;
    static const char tail[]="\r\nUser-Agent: fetin\r\nConnection: close\r\n\r\n";
    memcpy(request+rlen,tail,sizeof(tail)-1u);
    rlen+=(int)(sizeof(tail)-1u);
    (void)parts;
    if(tls_send_app((const uint8_t *)request,(unsigned)rlen)!=0){
        tls_tcp_close();
        return -101;
    }
    unsigned total=0;
    for(;;){
        unsigned got=0;
        int r=tls_recv_app(tls_reply+total,sizeof(tls_reply)-total,&got);
        if(r<0){tls_tcp_close();return -6;}
        if(r==0)break;
        total+=(unsigned)r;
        if(total>=sizeof(tls_reply)-8192u){tls_tcp_close();return -6;}
    }
    /* best-effort close_notify */
    {
        uint8_t alert[2]={1,0};
        (void)tls_send_record(21,alert,2);
    }
    tls_tcp_close();
    /* HTTP status + header end, mirroring http_get. */
    unsigned hdr_end=0;
    int found=0;
    if(total>=4){
        for(unsigned i=0;i+3<total;i++){
            if(tls_reply[i]=='\r'&&tls_reply[i+1]=='\n'&&
               tls_reply[i+2]=='\r'&&tls_reply[i+3]=='\n'){hdr_end=i;found=1;break;}
        }
    }
    if(!found||total<12u||strncmp((const char *)tls_reply,"HTTP/1.",7))return -6;
    int status=(tls_reply[9]-'0')*100+(tls_reply[10]-'0')*10+(tls_reply[11]-'0');
    if(status!=200)return -status;
    *body_out=tls_reply+hdr_end+4;
    return (long)(total-(hdr_end+4u));
}
#endif
