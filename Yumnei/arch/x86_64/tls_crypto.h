/* TLS 1.2 client crypto primitives for fetin/ypt HTTPS.
   Included once by kernel64.c after accounts64.h, so sha256() is the
   implementation from there. Everything here is static/freestanding. */
#ifndef YUMNEI_TLS_CRYPTO_H
#define YUMNEI_TLS_CRYPTO_H

/* ---- HMAC-SHA256 (two-part data) and the TLS PRF ---- */
static void tls_hmac2(const uint8_t *key,size_t key_len,
                      const uint8_t *d1,size_t n1,const uint8_t *d2,size_t n2,
                      uint8_t out[32])
{
    static uint8_t stage[64+16400];
    uint8_t k0[64],inner[32];
    memset(k0,0,sizeof(k0));
    if(key_len>64)sha256(key,key_len,k0);
    else memcpy(k0,key,key_len);
    size_t total=64+n1+n2;
    if(total>sizeof(stage)){memset(out,0,32);return;}
    for(unsigned i=0;i<64;i++)stage[i]=k0[i]^0x36u;
    if(n1)memcpy(stage+64,d1,n1);
    if(n2)memcpy(stage+64+n1,d2,n2);
    sha256(stage,total,inner);
    for(unsigned i=0;i<64;i++)stage[i]=k0[i]^0x5cu;
    memcpy(stage+64,inner,32);
    sha256(stage,96,out);
}
static void tls_prf(const uint8_t *secret,size_t seclen,const char *label,
                    const uint8_t *seed,size_t seedlen,uint8_t *out,size_t outlen)
{
    uint8_t seedbuf[320];
    size_t lablen=strlen(label);
    if(lablen+seedlen>sizeof(seedbuf)){memset(out,0,outlen);return;}
    memcpy(seedbuf,label,lablen);
    if(seedlen)memcpy(seedbuf+lablen,seed,seedlen);
    size_t sl=lablen+seedlen;
    uint8_t a[32];
    tls_hmac2(secret,seclen,seedbuf,sl,NULL,0,a);
    size_t done=0;
    while(done<outlen){
        uint8_t chunk[32];
        tls_hmac2(secret,seclen,a,32,seedbuf,sl,chunk);
        size_t take=outlen-done<32?outlen-done:32;
        memcpy(out+done,chunk,take);
        done+=take;
        tls_hmac2(secret,seclen,a,32,NULL,0,a);
    }
}

/* ---- AES (encrypt only; GCM CTR mode) with computed S-box ---- */
static uint8_t aes_sbox[256];
static int aes_sbox_ready;
static uint8_t aes_xtime(uint8_t x){return (uint8_t)((uint8_t)(x<<1)^((x&0x80u)?0x1bu:0u));}
static uint8_t aes_gfmul(uint8_t a,uint8_t b){
    uint8_t r=0;
    while(b){if(b&1u)r^=a;a=aes_xtime(a);b>>=1;}
    return r;
}
static void aes_init_sbox(void){
    if(aes_sbox_ready)return;
    for(unsigned i=0;i<256;i++){
        uint8_t inv=0;
        if(i){
            uint8_t base=(uint8_t)i,result=1; unsigned e=254;
            while(e){if(e&1u)result=aes_gfmul(result,base);base=aes_gfmul(base,base);e>>=1;}
            inv=result;
        }
        uint8_t s=inv;
        s^=(uint8_t)(((unsigned)inv<<1)|(inv>>7));
        s^=(uint8_t)(((unsigned)inv<<2)|(inv>>6));
        s^=(uint8_t)(((unsigned)inv<<3)|(inv>>5));
        s^=(uint8_t)(((unsigned)inv<<4)|(inv>>4));
        aes_sbox[i]=(uint8_t)(s^0x63u);
    }
    aes_sbox_ready=1;
}
struct tls_aes { uint8_t rk[240]; int rounds; };
static void tls_aes_init(struct tls_aes *ctx,const uint8_t *key,size_t len){
    static const uint8_t rcon[10]={0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};
    aes_init_sbox();
    unsigned nk=(unsigned)(len/4u);
    ctx->rounds=(int)nk+6;
    memcpy(ctx->rk,key,len);
    unsigned words=nk, ri=0;
    while(words<(unsigned)(4*(ctx->rounds+1))){
        uint8_t t[4];
        memcpy(t,ctx->rk+words*4u-4u,4);
        if(words%nk==0){
            uint8_t u=t[0];
            t[0]=aes_sbox[t[1]];t[1]=aes_sbox[t[2]];t[2]=aes_sbox[t[3]];t[3]=aes_sbox[u];
            t[0]^=rcon[ri++];
        }else if(nk>6&&words%nk==4){
            for(unsigned i=0;i<4;i++)t[i]=aes_sbox[t[i]];
        }
        for(unsigned i=0;i<4;i++)
            ctx->rk[words*4u+i]=ctx->rk[(words-nk)*4u+i]^t[i];
        words++;
    }
}
static void tls_aes_encrypt(const struct tls_aes *ctx,const uint8_t in[16],uint8_t out[16]){
    uint8_t s[16];
    for(unsigned i=0;i<16;i++)s[i]=in[i]^ctx->rk[i];
    for(int round=1;round<ctx->rounds;round++){
        uint8_t t[16];
        for(unsigned i=0;i<16;i++)t[i]=aes_sbox[s[i]];
        for(unsigned r=0;r<4;r++)
            for(unsigned c=0;c<4;c++)
                s[r+4*c]=t[r+4*((c+r)&3u)];
        for(unsigned c=0;c<4;c++){
            uint8_t *col=s+4*c;
            uint8_t a0=col[0],a1=col[1],a2=col[2],a3=col[3];
            col[0]=aes_gfmul(a0,2)^aes_gfmul(a1,3)^a2^a3;
            col[1]=a0^aes_gfmul(a1,2)^aes_gfmul(a2,3)^a3;
            col[2]=a0^a1^aes_gfmul(a2,2)^aes_gfmul(a3,3);
            col[3]=aes_gfmul(a0,3)^a1^a2^aes_gfmul(a3,2);
        }
        for(unsigned i=0;i<16;i++)s[i]^=ctx->rk[round*16+(int)i];
    }
    {
        uint8_t t[16];
        for(unsigned i=0;i<16;i++)t[i]=aes_sbox[s[i]];
        for(unsigned r=0;r<4;r++)
            for(unsigned c=0;c<4;c++)
                out[r+4*c]=t[r+4*((c+r)&3u)]^ctx->rk[ctx->rounds*16+(int)(r+4*c)];
    }
}

/* ---- AES-GCM (one-shot over a whole record) ---- */
struct tls_gcm { struct tls_aes aes; uint8_t h[16]; uint8_t ek_j0[16]; };
static void gcm_mul(const uint8_t a[16],const uint8_t b[16],uint8_t out[16]){
    uint64_t zhi=0,zlo=0,vhi=0,vlo=0;
    for(unsigned i=0;i<8;i++)vhi=(vhi<<8)|b[i];
    for(unsigned i=0;i<8;i++)vlo=(vlo<<8)|b[8+i];
    for(unsigned i=0;i<128;i++){
        if((a[i/8u]>>(7u-(i&7u)))&1u){zhi^=vhi;zlo^=vlo;}
        int lsb=(vlo&1u)!=0;
        vlo=(vlo>>1)|(vhi<<63);
        vhi>>=1;
        if(lsb)vhi^=0xe100000000000000ull;
    }
    for(unsigned i=0;i<8;i++)out[i]=(uint8_t)(zhi>>(56u-8u*i));
    for(unsigned i=0;i<8;i++)out[8+i]=(uint8_t)(zlo>>(56u-8u*i));
}
static void gcm_absorb(const uint8_t h[16],uint8_t y[16],const uint8_t *data,size_t len){
    size_t off=0;
    while(off<len){
        size_t take=len-off<16?len-off:16;
        uint8_t blk[16]={0},next[16];
        memcpy(blk,data+off,take);
        for(unsigned i=0;i<16;i++)y[i]^=blk[i];
        gcm_mul(y,h,next);
        memcpy(y,next,16);
        off+=take;
    }
}
static void tls_gcm_init(struct tls_gcm *g,const uint8_t *key,size_t keylen,
                         const uint8_t nonce[12]){
    tls_aes_init(&g->aes,key,keylen);
    uint8_t zero[16]={0};
    tls_aes_encrypt(&g->aes,zero,g->h);
    uint8_t j0[16]={0};
    memcpy(j0,nonce,12);
    j0[15]=1;
    tls_aes_encrypt(&g->aes,j0,g->ek_j0);
}
static void gcm_compute_tag(const struct tls_gcm *g,const uint8_t *aad,size_t aadlen,
                            const uint8_t *ct,size_t ctlen,uint8_t tag[16]){
    uint8_t y[16]={0},lenblk[16]={0};
    gcm_absorb(g->h,y,aad,aadlen);
    gcm_absorb(g->h,y,ct,ctlen);
    for(unsigned i=0;i<8;i++)lenblk[i]=(uint8_t)(((uint64_t)aadlen*8u)>>(56u-8u*i));
    for(unsigned i=0;i<8;i++)lenblk[8+i]=(uint8_t)(((uint64_t)ctlen*8u)>>(56u-8u*i));
    for(unsigned i=0;i<16;i++)y[i]^=lenblk[i];
    uint8_t next[16];
    gcm_mul(y,g->h,next);
    for(unsigned i=0;i<16;i++)tag[i]=next[i]^g->ek_j0[i];
}
static void gcm_ctr_crypt(const struct tls_gcm *g,const uint8_t nonce[12],
                          const uint8_t *in,size_t len,uint8_t *out){
    uint8_t counter[16]={0},stream[16];
    memcpy(counter,nonce,12);
    counter[15]=2;
    size_t off=0;
    while(off<len){
        tls_aes_encrypt(&g->aes,counter,stream);
        size_t take=len-off<16?len-off:16;
        for(size_t i=0;i<take;i++)out[off+i]=in[off+i]^stream[i];
        uint32_t c=(uint32_t)counter[12]<<24|(uint32_t)counter[13]<<16|
                   (uint32_t)counter[14]<<8|counter[15];
        c++;
        counter[12]=(uint8_t)(c>>24);counter[13]=(uint8_t)(c>>16);
        counter[14]=(uint8_t)(c>>8);counter[15]=(uint8_t)c;
        off+=take;
    }
}
/* encrypt!=0: out=ciphertext, tag_out set. encrypt==0: verify tag_in,
   then out=plaintext. Returns 0 on success, -1 on tag mismatch. */
static int tls_gcm_crypt(const uint8_t *key,size_t keylen,const uint8_t *nonce12,
                         const uint8_t *aad,size_t aadlen,
                         const uint8_t *in,size_t len,uint8_t *out,
                         const uint8_t *tag_in,uint8_t *tag_out,int encrypt){
    struct tls_gcm g;
    tls_gcm_init(&g,key,keylen,nonce12);
    if(encrypt){
        gcm_ctr_crypt(&g,nonce12,in,len,out);
        gcm_compute_tag(&g,aad,aadlen,out,len,tag_out);
        return 0;
    }
    uint8_t expect[16];
    gcm_compute_tag(&g,aad,aadlen,in,len,expect);
    uint8_t diff=0;
    for(unsigned i=0;i<16;i++)diff|=(uint8_t)(expect[i]^tag_in[i]);
    if(diff)return -1;
    gcm_ctr_crypt(&g,nonce12,in,len,out);
    return 0;
}

/* ---- P-256 field arithmetic (values kept reduced mod p) ---- */
typedef struct { uint64_t v[4]; } fe256;
static const fe256 fe_p = {{0xFFFFFFFFFFFFFFFFull,0x00000000FFFFFFFFull,
                            0x0000000000000000ull,0xFFFFFFFF00000001ull}};
static void fe_zero(fe256 *a){memset(a,0,sizeof(*a));}
static void fe_one(fe256 *a){fe_zero(a);a->v[0]=1;}
static int fe_iszero(const fe256 *a){return !(a->v[0]|a->v[1]|a->v[2]|a->v[3]);}
static int fe_cmp(const fe256 *a,const fe256 *b){
    for(int i=3;i>=0;i--){
        if(a->v[i]!=b->v[i])return a->v[i]>b->v[i]?1:-1;
    }
    return 0;
}
static unsigned fe_add_raw(const fe256 *a,const fe256 *b,fe256 *out){
    unsigned __int128 carry=0;
    for(unsigned i=0;i<4;i++){
        unsigned __int128 s=(unsigned __int128)a->v[i]+b->v[i]+carry;
        out->v[i]=(uint64_t)s;
        carry=s>>64;
    }
    return (unsigned)carry;
}
static int fe_sub_raw(const fe256 *a,const fe256 *b,fe256 *out){
    uint64_t borrow=0;
    for(unsigned i=0;i<4;i++){
        uint64_t bi=b->v[i]+borrow;
        uint64_t nb=bi<b->v[i];
        uint64_t av=a->v[i]; /* read before writing: out may alias a */
        out->v[i]=av-bi;
        borrow=(uint64_t)(nb||av<bi);
    }
    return (int)borrow;
}
static void fe_addmod(const fe256 *a,const fe256 *b,fe256 *out){
    fe256 t;
    unsigned carry=fe_add_raw(a,b,&t);
    if(carry){
        /* a+b wrapped past 2^256: result is t + (2^256 - p), still < p. */
        static const fe256 c256mp={{1ull,0xffffffff00000000ull,
            0xffffffffffffffffull,0xfffffffeull}};
        fe256 u;
        fe_add_raw(&t,&c256mp,&u);
        t=u;
    }else if(fe_cmp(&t,&fe_p)>=0){
        fe256 u;
        fe_sub_raw(&t,&fe_p,&u);
        t=u;
    }
    *out=t;
}
static void fe_submod(const fe256 *a,const fe256 *b,fe256 *out){
    fe256 t;
    if(fe_sub_raw(a,b,&t))fe_add_raw(&t,&fe_p,&t);
    *out=t;
}
static void fe_mulmod(const fe256 *a,const fe256 *b,fe256 *out){
    fe256 res,base;
    fe_zero(&res);
    base=*a;
    for(unsigned i=0;i<256;i++){
        int bit=(b->v[i/64u]>>(i%64u))&1u;
        if(bit)fe_addmod(&res,&base,&res);
        fe_addmod(&base,&base,&base);
    }
    *out=res;
}
static void fe_sqrmod(const fe256 *a,fe256 *out){fe_mulmod(a,a,out);}
static void fe_powmod(fe256 *out,const fe256 *a,const fe256 *exp){
    fe256 result;
    fe_one(&result);
    for(int i=255;i>=0;i--){
        fe_sqrmod(&result,&result);
        if((exp->v[i/64u]>>(i%64u))&1u)fe_mulmod(&result,a,&result);
    }
    *out=result;
}
static void fe_invmod(fe256 *out,const fe256 *a){
    fe256 exp;
    exp.v[0]=0xFFFFFFFFFFFFFFFDull; /* p-2 */
    exp.v[1]=0x00000000FFFFFFFFull;
    exp.v[2]=0x0000000000000000ull;
    exp.v[3]=0xFFFFFFFF00000001ull;
    fe_powmod(out,a,&exp);
}
static void fe_from_be(const uint8_t in[32],fe256 *out){
    for(unsigned i=0;i<4;i++){
        uint64_t w=0;
        for(unsigned k=0;k<8;k++)w|=((uint64_t)in[24u-8u*i+k])<<(56u-8u*k);
        out->v[i]=w;
    }
}
static void fe_to_be(const fe256 *a,uint8_t out[32]){
    for(unsigned j=0;j<32;j++)
        out[j]=(uint8_t)(a->v[3u-(j/8u)]>>(56u-8u*(j%8u)));
}
static int fe_eq(const fe256 *a,const fe256 *b){return fe_cmp(a,b)==0;}

/* P-256 generator and curve coefficient b (a = -3). */
static void ec_generator(fe256 *x,fe256 *y){
    static const uint8_t gx[32]={0x6b,0x17,0xd1,0xf2,0xe1,0x2c,0x42,0x47,
        0xf8,0xbc,0xe6,0xe5,0x63,0xa4,0x40,0xf2,0x77,0x03,0x7d,0x81,0x2d,
        0xeb,0x33,0xa0,0xf4,0xa1,0x39,0x45,0xd8,0x98,0xc2,0x96};
    static const uint8_t gy[32]={0x4f,0xe3,0x42,0xe2,0xfe,0x1a,0x7f,0x9b,
        0x8e,0xe7,0xeb,0x4a,0x7c,0x0f,0x9e,0x16,0x2b,0xce,0x33,0x57,0x6b,
        0x31,0x5e,0xce,0xcb,0xb6,0x40,0x68,0x37,0xbf,0x51,0xf5};
    fe_from_be(gx,x);
    fe_from_be(gy,y);
}
static void ec_b(fe256 *out){
    static const uint8_t b[32]={0x5a,0xc6,0x35,0xd8,0xaa,0x3a,0x93,0xe7,
        0xb3,0xeb,0xbd,0x55,0x76,0x98,0x86,0xbc,0x65,0x1d,0x06,0xb0,0xcc,
        0x53,0xb0,0xf6,0x3b,0xce,0x3c,0x3e,0x27,0xd2,0x60,0x4b};
    fe_from_be(b,out);
}
typedef struct { fe256 x,y,z; } ec_point; /* Jacobian; z==0 is infinity */
static void ec_double(const ec_point *p,ec_point *out){
    if(fe_iszero(&p->z)||fe_iszero(&p->y)){memset(out,0,sizeof(*out));return;}
    fe256 delta,gamma,beta,alpha,two,xmd,xpd;
    fe_sqrmod(&p->z,&delta);
    fe_sqrmod(&p->y,&gamma);
    fe_mulmod(&p->x,&gamma,&beta);
    fe_submod(&p->x,&delta,&xmd);
    fe_addmod(&p->x,&delta,&xpd);
    /* alpha = 3*(X-delta)*(X+delta) */
    fe_mulmod(&xmd,&xpd,&alpha);
    fe_addmod(&alpha,&alpha,&two);
    fe_addmod(&two,&alpha,&alpha);
    fe256 eightbeta,fourbeta;
    fe_addmod(&beta,&beta,&fourbeta);
    fe_addmod(&fourbeta,&fourbeta,&fourbeta);
    fe_addmod(&fourbeta,&fourbeta,&eightbeta);
    fe256 alpha2;
    fe_sqrmod(&alpha,&alpha2);
    fe_submod(&alpha2,&eightbeta,&out->x);
    fe256 yz,yz2;
    fe_addmod(&p->y,&p->z,&yz);
    fe_sqrmod(&yz,&yz2);
    fe_submod(&yz2,&gamma,&yz);
    fe_submod(&yz,&delta,&out->z);
    fe256 gamma2,eightgamma2;
    fe_sqrmod(&gamma,&gamma2);
    fe_addmod(&gamma2,&gamma2,&eightgamma2);
    fe_addmod(&eightgamma2,&eightgamma2,&eightgamma2);
    fe_addmod(&eightgamma2,&eightgamma2,&eightgamma2);
    fe256 inner;
    fe_submod(&fourbeta,&out->x,&inner);
    fe_mulmod(&alpha,&inner,&out->y);
    fe_submod(&out->y,&eightgamma2,&out->y);
}
static void ec_add(const ec_point *p,const ec_point *q,ec_point *out){
    if(fe_iszero(&p->z)){*out=*q;return;}
    if(fe_iszero(&q->z)){*out=*p;return;}
    fe256 z1z1,z2z2,u1,u2,s1,s2;
    fe_sqrmod(&p->z,&z1z1);
    fe_sqrmod(&q->z,&z2z2);
    fe_mulmod(&p->x,&z2z2,&u1);
    fe_mulmod(&q->x,&z1z1,&u2);
    fe256 z2z2z2,z1z1z1;
    fe_mulmod(&q->z,&z2z2,&z2z2z2);
    fe_mulmod(&p->z,&z1z1,&z1z1z1);
    fe_mulmod(&p->y,&z2z2z2,&s1);
    fe_mulmod(&q->y,&z1z1z1,&s2);
    if(fe_eq(&u1,&u2)){
        if(!fe_eq(&s1,&s2)){memset(out,0,sizeof(*out));return;}
        ec_double(p,out);
        return;
    }
    fe256 h,i_,jv,r,vv;
    fe_submod(&u2,&u1,&h);
    fe_addmod(&h,&h,&i_);
    fe_sqrmod(&i_,&i_);
    fe_mulmod(&h,&i_,&jv);
    fe_submod(&s2,&s1,&r);
    fe_addmod(&r,&r,&r);
    fe_mulmod(&u1,&i_,&vv);
    fe_sqrmod(&r,&out->x);
    fe256 two_v,two_s1j;
    fe_addmod(&vv,&vv,&two_v);
    fe_submod(&out->x,&jv,&out->x);
    fe_submod(&out->x,&two_v,&out->x);
    fe256 t;
    fe_submod(&vv,&out->x,&t);
    fe_mulmod(&r,&t,&out->y);
    fe_mulmod(&s1,&jv,&two_s1j);
    fe_addmod(&two_s1j,&two_s1j,&two_s1j);
    fe_submod(&out->y,&two_s1j,&out->y);
    fe256 zz;
    fe_addmod(&p->z,&q->z,&zz);
    fe_sqrmod(&zz,&zz);
    fe_submod(&zz,&z1z1,&zz);
    fe_submod(&zz,&z2z2,&zz);
    fe_mulmod(&zz,&h,&out->z);
}
static void ec_scalar_mult(ec_point *out,const ec_point *base,const uint8_t scalar_be[32]){
    ec_point result,addend;
    /* LSB-first double-and-add */
    memset(&result,0,sizeof(result));
    addend=*base;
    for(unsigned i=0;i<256;i++){
        unsigned byte=scalar_be[31u-(i/8u)];
        if((byte>>(i%8u))&1u){
            ec_point tmp;
            ec_add(&result,&addend,&tmp);
            result=tmp;
        }
        ec_double(&addend,&addend);
    }
    *out=result;
}
static int ec_to_affine(const ec_point *p,fe256 *x,fe256 *y){
    if(fe_iszero(&p->z))return -1;
    fe256 zinv,zinv2,zinv3;
    fe_invmod(&zinv,&p->z);
    fe_sqrmod(&zinv,&zinv2);
    fe_mulmod(&zinv2,&zinv,&zinv3);
    fe_mulmod(&p->x,&zinv2,x);
    fe_mulmod(&p->y,&zinv3,y);
    return 0;
}
static int ec_on_curve(const fe256 *x,const fe256 *y){
    fe256 lhs,rhs,t;
    fe_sqrmod(y,&lhs);
    fe_sqrmod(x,&t);
    fe_mulmod(&t,x,&rhs);
    fe256 three_x;
    fe_addmod(x,x,&three_x);
    fe_addmod(&three_x,x,&three_x);
    fe_submod(&rhs,&three_x,&rhs);
    ec_b(&t);
    fe_addmod(&rhs,&t,&rhs);
    return fe_eq(&lhs,&rhs);
}
/* ECDHE: private scalar (32 bytes BE) -> public point bytes (65, 0x04||X||Y). */
static int tls_ecdh_public(const uint8_t priv[32],uint8_t pub_out[65]){
    fe256 gx,gy;
    ec_generator(&gx,&gy);
    ec_point base,result;
    base.x=gx;base.y=gy;fe_one(&base.z);
    ec_scalar_mult(&result,&base,priv);
    fe256 x,y;
    if(ec_to_affine(&result,&x,&y)!=0)return -1;
    pub_out[0]=0x04;
    fe_to_be(&x,pub_out+1);
    fe_to_be(&y,pub_out+33);
    return 0;
}
/* ECDHE shared secret: raw X coordinate (32 bytes BE) of priv*peer. */
static int tls_ecdh_shared(const uint8_t priv[32],const uint8_t peer_pub[65],uint8_t out[32]){
    if(peer_pub[0]!=0x04)return -1;
    fe256 x,y;
    fe_from_be(peer_pub+1,&x);
    fe_from_be(peer_pub+33,&y);
    if(fe_cmp(&x,&fe_p)>=0||fe_cmp(&y,&fe_p)>=0)return -1;
    if(!ec_on_curve(&x,&y))return -1;
    ec_point base,result;
    base.x=x;base.y=y;fe_one(&base.z);
    ec_scalar_mult(&result,&base,priv);
    fe256 rx,ry;
    if(ec_to_affine(&result,&rx,&ry)!=0)return -1;
    fe_to_be(&rx,out);
    return 0;
}

/* ---- RSA verification (public exponent a small 64-bit value) ---- */
typedef struct { uint64_t v[64]; } bn256x;
static unsigned bn_limbs_for_bytes(unsigned nbytes){return (nbytes+7u)/8u;}
static void bn_from_be(const uint8_t *in,unsigned len,bn256x *out){
    memset(out,0,sizeof(*out));
    for(unsigned i=0;i<len;i++){
        unsigned pos=len-1u-i;
        out->v[pos/8u]|=(uint64_t)in[i]<<(8u*(pos%8u));
    }
}
static void bn_to_be(const bn256x *a,unsigned len,uint8_t *out){
    memset(out,0,len);
    for(unsigned i=0;i<len;i++){
        unsigned pos=len-1u-i;
        out[i]=(uint8_t)(a->v[pos/8u]>>(8u*(pos%8u)));
    }
}
static int bn_cmp_n(const bn256x *a,const bn256x *b,unsigned limbs){
    for(int i=(int)limbs-1;i>=0;i--){
        if(a->v[i]!=b->v[i])return a->v[i]>b->v[i]?1:-1;
    }
    return 0;
}
static unsigned bn_add_raw(const bn256x *a,const bn256x *b,bn256x *out,unsigned limbs){
    unsigned __int128 carry=0;
    for(unsigned i=0;i<limbs;i++){
        unsigned __int128 s=(unsigned __int128)a->v[i]+b->v[i]+carry;
        out->v[i]=(uint64_t)s;
        carry=s>>64;
    }
    return (unsigned)carry;
}
static void bn_sub_raw(const bn256x *a,const bn256x *b,bn256x *out,unsigned limbs){
    uint64_t borrow=0;
    for(unsigned i=0;i<limbs;i++){
        uint64_t bi=b->v[i]+borrow;
        uint64_t nb=bi<b->v[i];
        uint64_t av=a->v[i]; /* read before writing: out may alias a */
        out->v[i]=av-bi;
        borrow=(uint64_t)(nb||av<bi);
    }
}
static void bn_addmod(const bn256x *a,const bn256x *b,const bn256x *mod,
                      unsigned limbs,bn256x *out){
    bn256x t;
    unsigned carry=bn_add_raw(a,b,&t,limbs);
    /* On carry-out, subtracting mod in wrapping limb arithmetic still
       yields a+b-mod, which is the correct reduced result. */
    if(carry||bn_cmp_n(&t,mod,limbs)>=0)bn_sub_raw(&t,mod,&t,limbs);
    *out=t;
}
static void bn_mulmod(const bn256x *a,const bn256x *b,const bn256x *mod,
                      unsigned limbs,bn256x *out){
    /* double-and-add over the bits of b, MSB first */
    bn256x res;
    memset(&res,0,sizeof(res));
    unsigned top=limbs*64u;
    while(top>0){
        unsigned limb=(top-1u)/64u;
        if(b->v[limb]>>(top-1u)%64u)break;
        top--;
    }
    for(unsigned i=0;i<top;i++){
        unsigned bitpos=top-1u-i;
        bn_addmod(&res,&res,mod,limbs,&res);
        if((b->v[bitpos/64u]>>(bitpos%64u))&1u)bn_addmod(&res,a,mod,limbs,&res);
    }
    *out=res;
}
static void bn_modpow(bn256x *out,const bn256x *base,uint64_t exp,
                      const bn256x *mod,unsigned limbs){
    bn256x result;
    memset(&result,0,sizeof(result));
    result.v[0]=1;
    for(int i=63;i>=0;i--){
        bn_mulmod(&result,&result,mod,limbs,&result);
        if((exp>>i)&1ull)bn_mulmod(&result,base,mod,limbs,&result);
    }
    *out=result;
}
/* Verify an RSASSA-PKCS1-v1.5 SHA-256 signature. modulus_be may carry a
   leading zero byte; sig_be is exactly the modulus length. */
static int tls_rsa_sha256_verify(const uint8_t *mod_be,unsigned mod_len,
                                 uint64_t exponent,const uint8_t *sig,unsigned sig_len,
                                 const uint8_t digest[32]){
    static const uint8_t prefix[19]={0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,
        0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20};
    while(mod_len>1&&mod_be[0]==0){mod_be++;mod_len--;}
    if(mod_len==0||mod_len>512||sig_len!=mod_len)return -1;
    unsigned limbs=bn_limbs_for_bytes(mod_len);
    bn256x modnum,signum,m;
    bn_from_be(mod_be,mod_len,&modnum);
    bn_from_be(sig,sig_len,&signum);
    if(bn_cmp_n(&signum,&modnum,limbs)>=0)return -1;
    bn_modpow(&m,&signum,exponent,&modnum,limbs);
    static uint8_t em[512];
    bn_to_be(&m,mod_len,em);
    unsigned tail=19u+32u;
    if(mod_len<tail+11u)return -1;
    if(em[0]!=0x00||em[1]!=0x01)return -1;
    unsigned i=2;
    while(i<mod_len-tail&&em[i]==0xffu)i++;
    if(i<10u||i>=mod_len-tail||em[i]!=0x00)return -1;
    i++;
    if(memcmp(em+i,prefix,19)!=0)return -1;
    return memcmp(em+i+19,digest,32)==0?0:-1;
}

/* ---- PEM/base64 helper (certificate bundle scanning) ---- */
static int b64_val(int c){
    if(c>='A'&&c<='Z')return c-'A';
    if(c>='a'&&c<='z')return c-'a'+26;
    if(c>='0'&&c<='9')return c-'0'+52;
    if(c=='+')return 62;
    if(c=='/')return 63;
    return -1;
}
static int tls_b64_decode_block(const char *pem,unsigned pem_len,
                                uint8_t *out,unsigned cap,unsigned *out_len){
    unsigned acc=0,accbits=0,written=0;
    for(unsigned i=0;i<pem_len;i++){
        int c=(uint8_t)pem[i];
        if(c=='=')break;
        int v=b64_val(c);
        if(v<0)continue;
        acc=(acc<<6)|(unsigned)v;
        accbits+=6;
        if(accbits>=8){
            accbits-=8;
            if(written>=cap)return -1;
            out[written++]=(uint8_t)(acc>>accbits);
        }
    }
    *out_len=written;
    return 0;
}

/* ---- CMOS RTC -> Unix time (for certificate validity) ---- */
static uint8_t cmos_read(uint8_t reg){
    __asm__ volatile("outb %0,%1"::"a"(reg),"Nd"(0x70u));
    uint8_t v;
    __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(0x71u));
    return v;
}
static int tls_rtc_unix(uint64_t *unix_out){
    for(unsigned i=0;i<100000u;i++){
        if(!(cmos_read(0x0au)&0x80u))break;
        if(i+1u==100000u)return -1;
    }
    uint8_t regb=cmos_read(0x0bu);
    int bcd=(regb&0x04u)==0;
    int h24=(regb&0x02u)!=0;
    uint8_t sec=cmos_read(0x00),min=cmos_read(0x02),hour=cmos_read(0x04);
    uint8_t day=cmos_read(0x07),mon=cmos_read(0x08),year=cmos_read(0x09);
    if(bcd){
        sec=(uint8_t)((sec>>4)*10+(sec&15));
        min=(uint8_t)((min>>4)*10+(min&15));
        hour=(uint8_t)((hour>>4)*10+(hour&15));
        day=(uint8_t)((day>>4)*10+(day&15));
        mon=(uint8_t)((mon>>4)*10+(mon&15));
        year=(uint8_t)((year>>4)*10+(year&15));
    }
    if(!h24){
        int pm=(hour&0x80u)!=0;
        hour&=0x7fu;
        if(pm&&hour<12)hour+=12;
        if(!pm&&hour==12)hour=0;
    }
    unsigned full_year=2000u+year;
    if(mon<1u||mon>12u||day<1u||day>31u||hour>23u||min>59u||sec>60u)return -1;
    /* days from civil (Howard Hinnant's algorithm) */
    long y=(long)full_year;
    y-=mon<=2;
    long era=(y>=0?y:y-399)/400;
    unsigned yoe=(unsigned)(y-era*400);
    unsigned doy=(153*(mon+(mon>2?-3:9))+2)/5+(unsigned)day-1;
    unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    long days=era*146097+(long)doe-719468;
    *unix_out=(uint64_t)days*86400ull+(uint64_t)hour*3600ull+
              (uint64_t)min*60ull+sec;
    return 0;
}
#endif
