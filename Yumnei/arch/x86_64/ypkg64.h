/* Kernel-side .ypkg installer behind SYS_YPKG_INSTALL (ypt ins).
   Supports both containers the tools produce:
     - HEADER (52-byte YPKG header) + gzip tar with ypkgmft.ymft
       manifest (tools/ypkg.py build), files at archive_path ->
       install_path;
     - plain gzip tar (YumneiPKG repoctl) with YUMNEI-PACKAGE.json
       manifest, files at payload/<path> -> <path>.
   Progress is printed like the shell transcript:
     getting file (##############) 100%
     installing /etc/motd (########) 100%
     setting up triggers..... */
#ifndef YUMNEI_YPKG64_H
#define YUMNEI_YPKG64_H
#include "inflate64.h"

#define YPKG_PKG_MAX (2u*1024u*1024u)
#define YPKG_TAR_MAX (4u*1024u*1024u)
static uint8_t ypkg_pkg[YPKG_PKG_MAX];
static uint8_t ypkg_tar[YPKG_TAR_MAX];
static int ypkg_prog_started;

struct ypkg_entry {
    char name[256];
    uint32_t offset;
    uint32_t size;
    int is_dir;
};
static struct ypkg_entry ypkg_entries[128];
struct ypkg_file {
    char archive[256];
    char install[256];
    char sha[65];
    uint32_t size;
    int has_size;
};
struct ypkg_manifest {
    char name[64];
    char version[48];
    char architecture[32];
    char deps[16][64];
    unsigned dep_count;
    struct ypkg_file files[128];
    unsigned file_count;
};
static struct ypkg_manifest ypkg_mft;

static void ypkg_progress_line(const char *label,unsigned percent){
    static char line[128];
    if(percent>100u)percent=100u;
    unsigned filled=percent*14u/100u;
    unsigned at=0;
    if(ypkg_prog_started)line[at++]='\r';
    for(const char *p=label;*p&&at<60u;p++)line[at++]=*p;
    line[at++]=' ';line[at++]='(';
    for(unsigned i=0;i<14u;i++)line[at++]=i<filled?'#':' ';
    line[at++]=')';line[at++]=' ';
    char digits[4];
    unsigned nd=0,v=percent;
    if(!v)digits[nd++]='0';
    else {
        char rev[4];unsigned rn=0;
        while(v){rev[rn++]=(char)('0'+v%10u);v/=10u;}
        while(rn)digits[nd++]=rev[--rn];
    }
    for(unsigned i=0;i<nd;i++)line[at++]=digits[i];
    line[at++]='%';
    if(percent>=100u){line[at++]='\n';ypkg_prog_started=0;}
    else ypkg_prog_started=1;
    line[at]=0;
    console_write(line);
}
static void ypkg_getting_progress(unsigned done,unsigned total){
    if(done>=total)return; /* the caller prints the final 100% line once */
    ypkg_progress_line("getting file",total?done*100u/total:100u);
}
static const char *ypkg_find_sub(const char *start,const char *end,const char *needle){
    unsigned nl=(unsigned)strlen(needle);
    if(!nl)return start;
    for(const char *p=start;p+nl<=end;p++)
        if(!memcmp(p,needle,nl))return p;
    return NULL;
}
static int ypkg_json_string(const char *p,const char *end,char *out,unsigned cap){
    if(p>=end||*p!='"')return -1;
    p++;
    unsigned at=0;
    while(p<end&&*p!='"'){
        char c=*p++;
        if(c=='\\'&&p<end){
            char e=*p++;
            c=e=='n'?'\n':e=='t'?'\t':e=='r'?'\r':e;
        }
        if(at+1u<cap)out[at++]=c;
    }
    out[at]=0;
    return p<end?0:-1;
}
static const char *ypkg_json_value(const char *start,const char *end,const char *key){
    char pat[64];
    unsigned at=0;
    pat[at++]='"';
    for(const char *p=key;*p&&at+1u<sizeof(pat);p++)pat[at++]=*p;
    pat[at++]='"';
    pat[at]=0;
    const char *hit=ypkg_find_sub(start,end,pat);
    if(!hit)return NULL;
    const char *p=hit+at;
    while(p<end&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\r'||*p==':'))p++;
    return p<end?p:NULL;
}
static int ypkg_json_get(const char *start,const char *end,const char *key,
                         char *out,unsigned cap){
    const char *v=ypkg_json_value(start,end,key);
    if(!v)return -1;
    return ypkg_json_string(v,end,out,cap);
}
static int ypkg_json_get_uint(const char *start,const char *end,const char *key,
                              uint32_t *out){
    const char *v=ypkg_json_value(start,end,key);
    if(!v)return -1;
    uint32_t value=0;
    int any=0;
    while(v<end&&*v>='0'&&*v<='9'){value=value*10u+(uint32_t)(*v++-'0');any=1;}
    if(!any)return -1;
    *out=value;
    return 0;
}
static void ypkg_normalize_name(char *name){
    while(name[0]=='.'&&name[1]=='/'){
        unsigned i=0;
        while(name[i+1]){name[i]=name[i+2];i++;}
        name[i]=0;
    }
}
static unsigned ypkg_octal(const uint8_t *p,unsigned len){
    unsigned v=0;
    while(len&&(*p==' '||*p==0)){p++;len--;}
    while(len&&*p>='0'&&*p<='7'){v=v*8u+(unsigned)(*p++-'0');len--;}
    return v;
}
static int ypkg_parse_tar(const uint8_t *tar,unsigned tarlen,unsigned *count_out){
    unsigned count=0,off=0;
    char pending[256]="";
    while(off+512u<=tarlen){
        const uint8_t *hdr=tar+off;
        int allzero=1;
        for(unsigned i=0;i<512;i++)if(hdr[i]){allzero=0;break;}
        if(allzero)break;
        unsigned size=ypkg_octal(hdr+124,12);
        uint8_t type=hdr[156];
        char name[256];
        unsigned at=0;
        for(unsigned i=0;i<100u&&hdr[i]&&at+1u<sizeof(name);i++)name[at++]=hdr[i];
        name[at]=0;
        if(!memcmp(hdr+257,"ustar",5)){
            char prefix[156];
            unsigned pn=0;
            for(unsigned i=0;i<155u&&hdr[345+i]&&pn+1u<sizeof(prefix);i++)prefix[pn++]=hdr[345+i];
            prefix[pn]=0;
            if(pn){
                char joined[256];
                unsigned jn=0;
                for(unsigned i=0;prefix[i]&&jn+1u<sizeof(joined);i++)joined[jn++]=prefix[i];
                if(jn+1u<sizeof(joined))joined[jn++]='/';
                for(unsigned i=0;name[i]&&jn+1u<sizeof(joined);i++)joined[jn++]=name[i];
                joined[jn]=0;
                memcpy(name,joined,jn+1u);
            }
        }
        unsigned data_off=off+512u;
        unsigned padded=((size+511u)/512u)*512u;
        if(data_off+padded>tarlen&&type!='5')return -1;
        if(type=='L'){
            unsigned copy=size<255u?size:255u;
            memcpy(pending,tar+data_off,copy);
            pending[copy]=0;
            off=data_off+padded;
            continue;
        }
        if(type=='x'||type=='g'){
            unsigned p=0;
            while(p<size){
                unsigned reclen=0;
                unsigned q=p;
                while(q<p+size&&tar[data_off+q]>='0'&&tar[data_off+q]<='9'){
                    reclen=reclen*10u+(unsigned)(tar[data_off+q]-'0');
                    q++;
                }
                if(!reclen||p+reclen>size)break;
                const uint8_t *rec=tar+data_off+p;
                unsigned key_at=0;
                while(key_at+1u<reclen&&rec[key_at]!=' ')key_at++;
                if(type=='x'&&key_at+1u<reclen&&!memcmp(rec+key_at+1,"path=",5)){
                    unsigned vlen=reclen-(key_at+6u)-1u; /* exclude trailing newline */
                    if(vlen>=sizeof(pending))vlen=sizeof(pending)-1u;
                    memcpy(pending,rec+key_at+6u,vlen);
                    pending[vlen]=0;
                }
                p+=reclen;
            }
            off=data_off+padded;
            continue;
        }
        if(type=='0'||type=='\0'||type=='5'){
            if(count>=128u)return -1;
            struct ypkg_entry *e=&ypkg_entries[count];
            const char *use_name=pending[0]?pending:name;
            unsigned un=0;
            for(unsigned i=0;use_name[i]&&un+1u<sizeof(e->name);i++)e->name[un++]=use_name[i];
            e->name[un]=0;
            ypkg_normalize_name(e->name);
            e->offset=data_off;
            e->size=type=='5'?0:size;
            e->is_dir=type=='5';
            count++;
            pending[0]=0;
        }
        off=data_off+padded;
    }
    *count_out=count;
    return 0;
}
static struct ypkg_entry *ypkg_find_entry(const char *name){
    for(unsigned i=0;i<128u;i++){
        /* entries past count are zeroed by the caller before parsing */
        if(!ypkg_entries[i].name[0])continue;
        if(!strcmp(ypkg_entries[i].name,name))return &ypkg_entries[i];
    }
    return NULL;
}
static int ypkg_parse_manifest(const uint8_t *data,unsigned len){
    /* Copy to a NUL-terminated scratch (manifests are small). */
    static char text[65536];
    if(len>=sizeof(text))return -1;
    memcpy(text,data,len);
    text[len]=0;
    const char *start=text,*end=text+len;
    memset(&ypkg_mft,0,sizeof(ypkg_mft));
    if(ypkg_json_get(start,end,"name",ypkg_mft.name,sizeof(ypkg_mft.name))!=0)return -1;
    if(ypkg_json_get(start,end,"version",ypkg_mft.version,sizeof(ypkg_mft.version))!=0)return -1;
    if(ypkg_json_get(start,end,"architecture",ypkg_mft.architecture,
                     sizeof(ypkg_mft.architecture))!=0)
        memcpy(ypkg_mft.architecture,"any",4);
    const char *deps=ypkg_json_value(start,end,"dependencies");
    if(deps&&deps<end&&*deps=='['){
        const char *p=deps+1;
        while(p<end&&*p!=']'&&ypkg_mft.dep_count<16u){
            while(p<end&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\r'||*p==','))p++;
            if(p<end&&*p=='"'){
                if(ypkg_json_string(p,end,ypkg_mft.deps[ypkg_mft.dep_count],
                                    sizeof(ypkg_mft.deps[0]))!=0)break;
                ypkg_mft.dep_count++;
                while(p<end&&*p!='"')p++;
                if(p<end)p++;
            }else break;
        }
    }
    const char *files=ypkg_json_value(start,end,"files");
    if(!files||files>=end||*files!='[')return -1;
    const char *p=files+1;
    while(p<end){
        while(p<end&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\r'||*p==','))p++;
        if(p>=end||*p==']')break;
        if(*p!='{')return -1;
        const char *obj_start=p;
        int depth=0,in_str=0,esc=0;
        const char *q=p;
        for(;q<end;q++){
            char c=*q;
            if(in_str){
                if(esc)esc=0;
                else if(c=='\\')esc=1;
                else if(c=='"')in_str=0;
            }else if(c=='"')in_str=1;
            else if(c=='{')depth++;
            else if(c=='}'){
                depth--;
                if(!depth){q++;break;}
            }
        }
        if(depth)return -1;
        if(ypkg_mft.file_count>=128u)return -1;
        struct ypkg_file *f=&ypkg_mft.files[ypkg_mft.file_count];
        char pathbuf[256]={0},archbuf[256]={0};
        int has_path=ypkg_json_get(obj_start,q,"path",pathbuf,sizeof(pathbuf))==0;
        int has_arch=ypkg_json_get(obj_start,q,"archive_path",archbuf,sizeof(archbuf))==0;
        char installbuf[256]={0};
        int has_inst=ypkg_json_get(obj_start,q,"install_path",installbuf,sizeof(installbuf))==0;
        if(ypkg_json_get(obj_start,q,"sha256",f->sha,sizeof(f->sha))!=0)return -1;
        if(has_arch){
            memcpy(f->archive,archbuf,strlen(archbuf)+1u);
        }else if(has_path){
            /* repoctl layout: payload/<path> */
            unsigned at=0;
            const char *pre="payload/";
            while(*pre&&at+1u<sizeof(f->archive))f->archive[at++]=*pre++;
            for(unsigned i=0;pathbuf[i]&&at+1u<sizeof(f->archive);i++)f->archive[at++]=pathbuf[i];
            f->archive[at]=0;
        }else return -1;
        const char *inst=has_inst?installbuf:pathbuf;
        if(!has_inst&&!has_path)return -1;
        memcpy(f->install,inst,strlen(inst)+1u);
        uint32_t sz=0;
        f->has_size=ypkg_json_get_uint(obj_start,q,"size",&sz)==0;
        f->size=sz;
        ypkg_mft.file_count++;
        p=q;
    }
    return ypkg_mft.file_count?0:-1;
}
static int ypkg_path_safe(const char *path){
    if(!path[0]||path[0]=='/')return 0;
    const char *p=path;
    while(*p){
        const char *slash=p;
        while(*slash&&*slash!='/')slash++;
        unsigned len=(unsigned)(slash-p);
        if(len==0)return 0;
        if(len==2u&&p[0]=='.'&&p[1]=='.')return 0;
        if(len==1u&&p[0]=='.')return 0;
        for(unsigned i=0;i<len;i++)if(p[i]=='\\')return 0;
        p=*slash=='/'?slash+1:slash;
    }
    return 1;
}
static void ypkg_mkdir_parents(const char *dest){
    char prefix[512];
    unsigned at=0;
    for(unsigned i=0;dest[i]&&at+1u<sizeof(prefix);i++){
        prefix[at++]=dest[i];
        if(dest[i]=='/'&&i){
            prefix[at]=0;
            (void)yn_rootfs_mkdir(prefix);
        }
    }
}
static int ypkg_update_db(void){
    static char db[16384];
    unsigned len=0;
    size_t size=0;
    if(yn_rootfs_read("/var/lib/ypt/installed.json",db,sizeof(db)-1u,&size)==0){
        len=(unsigned)size;
    }else{
        const char *init="{\"format\":\"yumnei-ypt-db\",\"version\":1,\"packages\":{}}";
        memcpy(db,init,strlen(init)+1u);
        len=(unsigned)strlen(init);
    }
    static char entry[8192];
    unsigned at=0;
    entry[at++]='"';
    for(const char *p=ypkg_mft.name;*p&&at+1u<sizeof(entry);p++)entry[at++]=*p;
    const char *mid="\":{\"version\":\"";
    for(const char *p=mid;*p&&at+1u<sizeof(entry);p++)entry[at++]=*p;
    for(const char *p=ypkg_mft.version;*p&&at+1u<sizeof(entry);p++)entry[at++]=*p;
    const char *mid2="\",\"files\":[";
    for(const char *p=mid2;*p&&at+1u<sizeof(entry);p++)entry[at++]=*p;
    for(unsigned i=0;i<ypkg_mft.file_count;i++){
        if(i){
            if(at+1u>=sizeof(entry))return -1;
            entry[at++]=',';
        }
        if(at+1u>=sizeof(entry))return -1;
        entry[at++]='"';
        for(const char *p=ypkg_mft.files[i].install;*p&&at+1u<sizeof(entry);p++)entry[at++]=*p;
        if(at+1u>=sizeof(entry))return -1;
        entry[at++]='"';
    }
    const char *tail="]}}";
    for(const char *p=tail;*p&&at+1u<sizeof(entry);p++)entry[at++]=*p;
    entry[at]=0;
    const char *pkgs=ypkg_find_sub(db,db+len,"\"packages\"");
    if(!pkgs)return -1;
    const char *brace=pkgs;
    while(brace<db+len&&*brace!='{')brace++;
    if(brace>=db+len)return -1;
    unsigned brace_at=(unsigned)(brace-db);
    /* existing entry for this package? */
    char namepat[80];
    unsigned npat=0;
    namepat[npat++]='"';
    for(const char *p=ypkg_mft.name;*p&&npat+1u<sizeof(namepat);p++)namepat[npat++]=*p;
    namepat[npat++]='"';
    namepat[npat]=0;
    const char *existing=ypkg_find_sub(db+brace_at,db+len,namepat);
    unsigned insert_at,insert_len=at,remove_len=0;
    if(existing){
        /* replace [existing, matching-object-end) */
        const char *vobj=existing;
        while(vobj<db+len&&*vobj!='{')vobj++;
        if(vobj>=db+len)return -1;
        int depth=0,in_str=0,esc=0;
        const char *q=vobj;
        for(;q<db+len;q++){
            char c=*q;
            if(in_str){if(esc)esc=0;else if(c=='\\')esc=1;else if(c=='"')in_str=0;}
            else if(c=='"')in_str=1;
            else if(c=='{')depth++;
            else if(c=='}'&&--depth==0){q++;break;}
        }
        insert_at=(unsigned)(existing-db);
        remove_len=(unsigned)(q-existing);
    }else{
        unsigned probe=brace_at+1u;
        while(probe<len&&(db[probe]==' '||db[probe]=='\t'||db[probe]=='\n'||db[probe]=='\r'))probe++;
        if(probe<len&&db[probe]=='}'){
            insert_at=brace_at+1u;
        }else{
            /* insert "entry," after the opening brace */
            if(len+at+1u>=sizeof(db))return -1;
            insert_at=brace_at+1u;
            /* shift tail right by at+1, then write entry and comma */
            memmove(db+insert_at+at+1u,db+insert_at,len-insert_at+1u);
            memcpy(db+insert_at,entry,at);
            db[insert_at+at]=',';
            len+=at+1u;
            db[len]=0;
            return yn_rootfs_write("/var/lib/ypt/installed.json",db,len)==0?0:-1;
        }
    }
    if(len-remove_len+insert_len>=sizeof(db))return -1;
    memmove(db+insert_at+insert_len,db+insert_at+remove_len,
            len-(insert_at+remove_len)+1u);
    memcpy(db+insert_at,entry,insert_len);
    len=len-remove_len+insert_len;
    db[len]=0;
    return yn_rootfs_write("/var/lib/ypt/installed.json",db,len)==0?0:-1;
}
static int ypkg_sha_matches(const uint8_t *data,unsigned len,const char *expect_hex){
    uint8_t digest[32];
    sha256(data,len,digest);
    static const char hexd[]="0123456789abcdef";
    for(unsigned i=0;i<32;i++){
        char hi=hexd[digest[i]>>4],lo=hexd[digest[i]&15u];
        char ehi=expect_hex[i*2u],elo=expect_hex[i*2u+1u];
        if(ehi>='A'&&ehi<='F')ehi=(char)(ehi-'A'+'a');
        if(elo>='A'&&elo<='F')elo=(char)(elo-'A'+'a');
        if(hi!=ehi||lo!=elo)return 0;
    }
    return expect_hex[64]==0;
}
/* Install the package at path. Return codes: 0 ok, -1 not found,
   -2 invalid package, -3 wrong architecture, -4 missing dependency,
   -5 checksum mismatch, -7 write failure, -8 too large. */
static int ypkg_install(const char *path){
    unsigned entry_count=0;
    memset(ypkg_entries,0,sizeof(ypkg_entries));
    if(!yn_rootfs_exists(path))return -1;
    size_t pkg_size=0;
    ypkg_prog_started=0;
    if(yn_rootfs_read(path,ypkg_pkg,sizeof(ypkg_pkg),&pkg_size)!=0)return -8;
    const uint8_t *gz=ypkg_pkg;
    unsigned gz_len=(unsigned)pkg_size;
    int variant=2; /* repoctl plain tar.gz */
    if(pkg_size>=52&&!memcmp(ypkg_pkg,"YPKG",4)){
        unsigned ver=(unsigned)ypkg_pkg[4]|((unsigned)ypkg_pkg[5]<<8);
        unsigned flags=(unsigned)ypkg_pkg[6]|((unsigned)ypkg_pkg[7]<<8);
        uint32_t mlen=(uint32_t)ypkg_pkg[8]|((uint32_t)ypkg_pkg[9]<<8)|
                      ((uint32_t)ypkg_pkg[10]<<16)|((uint32_t)ypkg_pkg[11]<<24);
        uint64_t plen=0;
        for(unsigned i=0;i<8u;i++)plen|=((uint64_t)ypkg_pkg[12u+i])<<(8u*i);
        if(ver!=1u||flags!=0||mlen!=0||plen!=pkg_size-52u)return -2;
        uint8_t digest[32];
        sha256(ypkg_pkg+52,(unsigned)plen,digest);
        if(memcmp(digest,ypkg_pkg+20,32)!=0)return -2;
        gz=ypkg_pkg+52;
        gz_len=(unsigned)plen;
        variant=1;
    }
    unsigned tar_len=0;
    ypkg_prog_started=0;
    if(yn_gunzip(gz,gz_len,ypkg_tar,sizeof(ypkg_tar),&tar_len,
                ypkg_getting_progress)!=0){
        if(ypkg_prog_started){console_write("\n");ypkg_prog_started=0;}
        return -2;
    }
    ypkg_progress_line("getting file",100);
    if(ypkg_parse_tar(ypkg_tar,tar_len,&entry_count)!=0)return -2;
    const char *mname=variant==1?"ypkgmft.ymft":"YUMNEI-PACKAGE.json";
    struct ypkg_entry *mentry=ypkg_find_entry(mname);
    if(!mentry&&variant==1)mentry=ypkg_find_entry("YUMNEI-PACKAGE.json");
    if(!mentry&&variant==2)mentry=ypkg_find_entry("ypkgmft.ymft");
    if(!mentry)return -2;
    if(ypkg_parse_manifest(ypkg_tar+mentry->offset,mentry->size)!=0)return -2;
    if(strcmp(ypkg_mft.architecture,"x86_64")&&strcmp(ypkg_mft.architecture,"any"))
        return -3;
    for(unsigned i=0;i<ypkg_mft.file_count;i++){
        if(!ypkg_path_safe(ypkg_mft.files[i].install))return -2;
        if(!ypkg_path_safe(ypkg_mft.files[i].archive)&&
           strncmp(ypkg_mft.files[i].archive,"payload/",8)==0&&
           !ypkg_path_safe(ypkg_mft.files[i].archive+8))return -2;
    }
    /* dependencies must already be recorded as installed */
    {
        static char db[8192];
        size_t dbsize=0;
        unsigned have_db=yn_rootfs_read("/var/lib/ypt/installed.json",db,
                                        sizeof(db)-1u,&dbsize)==0;
        if(have_db)db[dbsize]=0;
        for(unsigned d=0;d<ypkg_mft.dep_count;d++){
            const char *dep=ypkg_mft.deps[d];
            int found=0;
            if(have_db){
                char pat[80];
                unsigned at=0;
                pat[at++]='"';
                for(const char *p=dep;*p&&at+1u<sizeof(pat);p++)pat[at++]=*p;
                pat[at++]='"';
                pat[at]=0;
                found=ypkg_find_sub(db,db+dbsize,pat)!=NULL;
            }
            if(!found){
                console_write("ypt: missing dependency: ");
                console_write(dep);
                console_write("\n");
                return -4;
            }
        }
    }
    /* verify every payload file before writing anything */
    for(unsigned i=0;i<ypkg_mft.file_count;i++){
        struct ypkg_file *f=&ypkg_mft.files[i];
        struct ypkg_entry *e=ypkg_find_entry(f->archive);
        if(!e)return -2;
        if(e->is_dir)return -2;
        if(f->has_size&&f->size!=e->size)return -5;
        if(!ypkg_sha_matches(ypkg_tar+e->offset,e->size,f->sha))return -5;
    }
    /* write pass with per-file progress */
    for(unsigned i=0;i<ypkg_mft.file_count;i++){
        struct ypkg_file *f=&ypkg_mft.files[i];
        struct ypkg_entry *e=ypkg_find_entry(f->archive);
        static char label[96];
        unsigned at=0;
        const char *pre="installing /";
        while(*pre&&at<sizeof(label)-1u)label[at++]=*pre++;
        for(const char *p=f->install;*p&&at<sizeof(label)-1u;p++)label[at++]=*p;
        label[at]=0;
        char dest[512];
        unsigned dn=0;
        dest[dn++]='/';
        for(const char *p=f->install;*p&&dn+1u<sizeof(dest);p++)dest[dn++]=*p;
        dest[dn]=0;
        ypkg_mkdir_parents(dest);
        ypkg_prog_started=0;
        ypkg_progress_line(label,50);
        if(yn_rootfs_write(dest,ypkg_tar+e->offset,e->size)!=0)return -7;
        ypkg_progress_line(label,100);
    }
    console_write("setting up triggers.....\n");
    if(ypkg_update_db()!=0)return -7;
    return 0;
}
#endif
