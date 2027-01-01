#include <stddef.h>
#include <stdint.h>

void *memcpy(void *destination,const void *source,size_t length){
    uint8_t *d=destination;const uint8_t *s=source;for(size_t i=0;i<length;i++)d[i]=s[i];return destination;
}
void *memmove(void *destination,const void *source,size_t length){
    uint8_t *d=destination;const uint8_t *s=source;
    if(d<s){for(size_t i=0;i<length;i++)d[i]=s[i];}
    else{for(size_t i=length;i>0;i--)d[i-1]=s[i-1];}
    return destination;
}
void *memset(void *destination,int value,size_t length){
    uint8_t *d=destination;for(size_t i=0;i<length;i++)d[i]=(uint8_t)value;return destination;
}
int memcmp(const void *left,const void *right,size_t length){
    const uint8_t *a=left,*b=right;for(size_t i=0;i<length;i++)if(a[i]!=b[i])return a[i]<b[i]?-1:1;return 0;
}
size_t strlen(const char *s){size_t n=0;if(s)while(s[n])n++;return n;}
int strcmp(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return (unsigned char)*a-(unsigned char)*b;}
int strncmp(const char *a,const char *b,size_t n){for(size_t i=0;i<n;i++){unsigned char x=(unsigned char)a[i],y=(unsigned char)b[i];if(x!=y)return x-y;if(!x)return 0;}return 0;}
char *strcpy(char *d,const char *s){char *r=d;while((*d++=*s++)){}return r;}
char *strncpy(char *d,const char *s,size_t n){size_t i=0;for(;i<n&&s[i];i++)d[i]=s[i];for(;i<n;i++)d[i]=0;return d;}
char *strcat(char *d,const char *s){char *r=d;while(*d)d++;while((*d++=*s++)){}return r;}
char *strchr(const char *s,int c){while(*s){if(*s==(char)c)return (char*)s;s++;}return c==0?(char*)s:NULL;}
char *strstr(const char *haystack,const char *needle){
    if(!*needle)return (char*)haystack;
    for(;*haystack;haystack++){
        const char *h=haystack,*n=needle;
        while(*n&&*h==*n){h++;n++;}
        if(!*n)return (char*)haystack;
    }
    return NULL;
}
