/* Minimal X.509 (RSA/SHA-256) parsing and chain verification for the
   TLS client. Only sha256WithRSAEncryption signatures and RSA keys are
   accepted, which covers the public Web PKI serving GitHub and most
   HTTPS hosts. Included once by kernel64.c after tls_crypto.h. */
#ifndef YUMNEI_TLS_X509_H
#define YUMNEI_TLS_X509_H

struct tls_cert {
    const uint8_t *der;
    unsigned der_len;
    const uint8_t *tbs;
    unsigned tbs_len;
    const uint8_t *issuer;
    unsigned issuer_len;
    const uint8_t *subject;
    unsigned subject_len;
    uint64_t not_before,not_after;
    const uint8_t *modulus;
    unsigned modulus_len;
    uint64_t exponent;
    const uint8_t *signature;
    unsigned signature_len;
    char san_dns[4][128];
    unsigned san_count;
};

/* Parse one DER length and the tag before it. On success *start is the
   element start (tag included), *content the value bytes. */
static int der_next(const uint8_t *p,const uint8_t *end,unsigned want_tag,
                    const uint8_t **start,const uint8_t **content,
                    unsigned *content_len,const uint8_t **next){
    if(p>=end)return -1;
    *start=p;
    if(*p!=want_tag)return -1;
    p++;
    if(p>=end)return -1;
    unsigned len=*p++;
    if(len&0x80u){
        unsigned nbytes=len&0x7fu;
        if(nbytes==0||nbytes>4||p+nbytes>end)return -1;
        len=0;
        for(unsigned i=0;i<nbytes;i++)len=(len<<8)|*p++;
    }
    if(p+len>end)return -1;
    *content=p;
    *content_len=len;
    *next=p+len;
    return 0;
}
static int der_oid_is(const uint8_t *content,unsigned len,const uint8_t *oid,unsigned oid_len){
    return len==oid_len&&memcmp(content,oid,oid_len)==0;
}
static int tls_time_parse(const uint8_t *p,unsigned len,int generalized,uint64_t *out){
    /* UTCTime YYMMDDHHMM[SS]Z / Generalized YYYYMMDDHHMM[SS]Z */
    unsigned at=0;
    unsigned year=0;
    if(generalized){
        if(len<14)return -1;
        for(unsigned i=0;i<4;i++){if(p[i]<'0'||p[i]>'9')return -1;year=year*10u+(unsigned)(p[i]-'0');}
        at=4;
    }else{
        if(len<11)return -1;
        unsigned yy=(unsigned)((p[0]-'0')*10+(p[1]-'0'));
        if(p[0]<'0'||p[0]>'9'||p[1]<'0'||p[1]>'9')return -1;
        year=yy>=50?1900u+yy:2000u+yy;
        at=2;
    }
    unsigned fields[5]={0,1,1,0,0}; /* month day hour min sec */
    for(unsigned f=0;f<5;f++){
        if(at+1>=len)break;
        if(p[at]<'0'||p[at]>'9'||p[at+1]<'0'||p[at+1]>'9')break;
        fields[f]=(unsigned)((p[at]-'0')*10+(p[at+1]-'0'));
        at+=2;
    }
    (void)len;
    unsigned month=fields[0],day=fields[1],hour=fields[2],min=fields[3],sec=fields[4];
    if(month<1u||month>12u||day<1u||day>31u||hour>23u||min>59u||sec>60u)return -1;
    long y=(long)year;
    y-=month<=2;
    long era=(y>=0?y:y-399)/400;
    unsigned yoe=(unsigned)(y-era*400);
    unsigned doy=(153*(month+(month>2?-3:9))+2)/5+day-1;
    unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    long days=era*146097+(long)doe-719468;
    *out=(uint64_t)days*86400ull+(uint64_t)hour*3600ull+(uint64_t)min*60ull+sec;
    return 0;
}
static const uint8_t oid_sha256_rsa[9]={0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b};
static const uint8_t oid_rsa_enc[9]={0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
static const uint8_t oid_san[3]={0x55,0x1d,0x11};

static int tls_x509_parse(const uint8_t *der,unsigned len,struct tls_cert *out){
    static const uint8_t dummy=0;
    (void)dummy;
    memset(out,0,sizeof(*out));
    out->der=der;
    out->der_len=len;
    const uint8_t *cert_start,*cert_content,*p,*end=der+len,*next;
    unsigned cert_len;
    if(der_next(der,end,0x30,&cert_start,&cert_content,&cert_len,&next)!=0||next!=end)
        return -1;
    p=cert_content;
    end=cert_content+cert_len;
    const uint8_t *tbs_start,*tbs_content,*after_tbs;
    unsigned tbs_len;
    if(der_next(p,end,0x30,&tbs_start,&tbs_content,&tbs_len,&after_tbs)!=0)return -1;
    out->tbs=tbs_start;
    out->tbs_len=(unsigned)(after_tbs-tbs_start);
    p=tbs_content;
    const uint8_t *tend=tbs_content+tbs_len;
    const uint8_t *s,*c,*nx;
    unsigned cl;
    if(p<tend&&*p==0xa0u){ /* [0] version */
        if(der_next(p,tend,0xa0,&s,&c,&cl,&nx)!=0)return -1;
        p=nx;
    }
    if(der_next(p,tend,0x02,&s,&c,&cl,&nx)!=0)return -1; /* serial */
    p=nx;
    if(der_next(p,tend,0x30,&s,&c,&cl,&nx)!=0)return -1; /* algid */
    {
        const uint8_t *os,*oc,*onx;
        unsigned ol;
        if(der_next(c,c+cl,0x06,&os,&oc,&ol,&onx)!=0||
           !der_oid_is(oc,ol,oid_sha256_rsa,sizeof(oid_sha256_rsa)))return -1;
    }
    p=nx;
    if(der_next(p,tend,0x30,&s,&c,&cl,&nx)!=0)return -1; /* issuer */
    out->issuer=s;
    out->issuer_len=(unsigned)(nx-s);
    p=nx;
    if(der_next(p,tend,0x30,&s,&c,&cl,&nx)!=0)return -1; /* validity */
    {
        const uint8_t *vs,*vc,*vnx;
        unsigned vl;
        if(der_next(c,c+cl,0x17,&vs,&vc,&vl,&vnx)==0){
            if(tls_time_parse(vc,vl,0,&out->not_before)!=0)return -1;
        }else if(der_next(c,c+cl,0x18,&vs,&vc,&vl,&vnx)==0){
            if(tls_time_parse(vc,vl,1,&out->not_before)!=0)return -1;
        }else return -1;
        p=vnx;
        if(der_next(p,c+cl,0x17,&vs,&vc,&vl,&vnx)==0){
            if(tls_time_parse(vc,vl,0,&out->not_after)!=0)return -1;
        }else if(der_next(p,c+cl,0x18,&vs,&vc,&vl,&vnx)==0){
            if(tls_time_parse(vc,vl,1,&out->not_after)!=0)return -1;
        }else return -1;
    }
    p=nx;
    if(der_next(p,tend,0x30,&s,&c,&cl,&nx)!=0)return -1; /* subject */
    out->subject=s;
    out->subject_len=(unsigned)(nx-s);
    p=nx;
    if(der_next(p,tend,0x30,&s,&c,&cl,&nx)!=0)return -1; /* SPKI */
    {
        const uint8_t *as,*ac,*anx;
        unsigned al;
        if(der_next(c,c+cl,0x30,&as,&ac,&al,&anx)!=0)return -1;
        const uint8_t *os,*oc,*onx;
        unsigned ol;
        if(der_next(ac,ac+al,0x06,&os,&oc,&ol,&onx)!=0||
           !der_oid_is(oc,ol,oid_rsa_enc,sizeof(oid_rsa_enc)))return -1;
        const uint8_t *bs,*bc,*bnx;
        unsigned bl;
        if(der_next(anx,c+cl,0x03,&bs,&bc,&bl,&bnx)!=0)return -1;
        if(!bl||bc[0]!=0)return -1;
        const uint8_t *rs,*rc,*rnx;
        unsigned rl;
        if(der_next(bc+1,bc+bl,0x30,&rs,&rc,&rl,&rnx)!=0)return -1;
        const uint8_t *ms,*mc,*mnx;
        unsigned ml;
        if(der_next(rc,rc+rl,0x02,&ms,&mc,&ml,&mnx)!=0)return -1;
        while(ml>1&&mc[0]==0){mc++;ml--;}
        out->modulus=mc;
        out->modulus_len=ml;
        const uint8_t *es,*ec,*enx;
        unsigned el;
        if(der_next(mnx,rc+rl,0x02,&es,&ec,&el,&enx)!=0)return -1;
        uint64_t e=0;
        if(el>8u)return -1;
        for(unsigned i=0;i<el;i++)e=(e<<8)|ec[i];
        out->exponent=e;
    }
    p=nx;
    /* remaining optional fields: [1]/[2] unique ids, [3] extensions */
    while(p<tend){
        const uint8_t *xs,*xc,*xnx;
        unsigned xl;
        uint8_t tag=*p;
        if(der_next(p,tend,tag,&xs,&xc,&xl,&xnx)!=0)break;
        if(tag==0xa3u){
            const uint8_t *seq_s,*seq_c,*seq_nx;
            unsigned seq_l;
            if(der_next(xc,xc+xl,0x30,&seq_s,&seq_c,&seq_l,&seq_nx)==0){
                const uint8_t *q=seq_c,*qend=seq_c+seq_l;
                while(q<qend){
                    const uint8_t *es,*ec2,*enx2;
                    unsigned el2;
                    if(der_next(q,qend,0x30,&es,&ec2,&el2,&enx2)!=0)break;
                    q=enx2;
                    const uint8_t *os,*oc,*onx;
                    unsigned ol;
                    if(der_next(ec2,ec2+el2,0x06,&os,&oc,&ol,&onx)!=0)continue;
                    if(!der_oid_is(oc,ol,oid_san,sizeof(oid_san)))continue;
                    const uint8_t *vp=onx;
                    /* optional BOOLEAN */
                    if(vp<ec2+el2&&*vp==0x01u){
                        const uint8_t *bs2,*bc2,*bnx2;
                        unsigned bl2;
                        if(der_next(vp,ec2+el2,0x01,&bs2,&bc2,&bl2,&bnx2)!=0)continue;
                        vp=bnx2;
                    }
                    const uint8_t *vs2,*vc2,*vnx2;
                    unsigned vl2;
                    if(der_next(vp,ec2+el2,0x04,&vs2,&vc2,&vl2,&vnx2)!=0)continue;
                    const uint8_t *gs,*gc,*gnx;
                    unsigned gl;
                    if(der_next(vc2,vc2+vl2,0x30,&gs,&gc,&gl,&gnx)!=0)continue;
                    const uint8_t *g=gc,*gend=gc+gl;
                    while(g<gend&&out->san_count<4u){
                        uint8_t gtag=*g;
                        /* primitive context tags carry their own length */
                        const uint8_t *gs2,*gc2,*gnx2;
                        unsigned gl2;
                        if(der_next(g,gend,gtag,&gs2,&gc2,&gl2,&gnx2)!=0)break;
                        if(gtag==0x82u){
                            unsigned copy=gl2<127u?gl2:127u;
                            memcpy(out->san_dns[out->san_count],gc2,copy);
                            out->san_dns[out->san_count][copy]=0;
                            out->san_count++;
                        }
                        g=gnx2;
                    }
                }
            }
        }
        p=xnx;
    }
    /* outer signature algorithm + BIT STRING */
    if(der_next(after_tbs,end,0x30,&s,&c,&cl,&nx)!=0)return -1;
    {
        const uint8_t *os,*oc,*onx;
        unsigned ol;
        if(der_next(c,c+cl,0x06,&os,&oc,&ol,&onx)!=0||
           !der_oid_is(oc,ol,oid_sha256_rsa,sizeof(oid_sha256_rsa)))return -1;
    }
    const uint8_t *bs,*bc,*bnx;
    unsigned bl;
    if(der_next(nx,end,0x03,&bs,&bc,&bl,&bnx)!=0)return -1;
    if(!bl||bc[0]!=0)return -1;
    out->signature=bc+1;
    out->signature_len=bl-1;
    return 0;
}
static int tls_cert_verify_sig(const struct tls_cert *cert,const struct tls_cert *issuer){
    uint8_t digest[32];
    sha256(cert->tbs,cert->tbs_len,digest);
    return tls_rsa_sha256_verify(issuer->modulus,issuer->modulus_len,
                                 issuer->exponent,cert->signature,
                                 cert->signature_len,digest);
}
static int tls_hostname_matches(const char *host,const struct tls_cert *leaf){
    for(unsigned i=0;i<leaf->san_count;i++){
        const char *san=leaf->san_dns[i];
        if(!strcmp(san,host))return 1;
        if(san[0]=='*'&&san[1]=='.'){
            const char *dot=strchr(host,'.');
            if(dot&&!strcmp(dot,san+1))return 1;
        }
    }
    return 0;
}
#endif
