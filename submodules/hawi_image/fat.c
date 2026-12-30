#include "output.h"
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

static uint8_t *disk,*table,*used;
static uint32_t bytes,sector,spc,reserved,copies,fat_sectors,root_entries,root_at,data_at,clusters,kind;
static int editing;
static void fail(const char *s) { fprintf(stderr,"error: %s\n",s);exit(1); }
static uint16_t r16(const uint8_t *p) { return p[0]|(uint16_t)p[1]<<8; }
static uint32_t r32(const uint8_t *p) { return r16(p)|(uint32_t)r16(p+2)<<16; }
static void w16(uint8_t *p,uint16_t v) { p[0]=v;p[1]=v>>8; }
static void w32(uint8_t *p,uint32_t v) { w16(p,v);w16(p+2,v>>16); }
static uint8_t *read_file(const char *name,uint32_t *size) {
    FILE *f=fopen(name,"rb");if(!f)fail("input cannot be read");
    if(fseek(f,0,SEEK_END))fail("input is not seekable");
    long n=ftell(f);if(n<512 || n>256*1024*1024)fail("unsupported input size");
    uint8_t *p=malloc((size_t)n);if(!p)fail("out of memory");
    rewind(f);if(fread(p,1,(size_t)n,f)!=(size_t)n || fclose(f))fail("input read failed");
    *size=(uint32_t)n;return p;
}
static uint8_t *block(uint32_t n) {
    if(n<2 || n>=clusters+2)fail("cluster outside data region");
    uint64_t at=(uint64_t)data_at+(uint64_t)(n-2)*spc*sector;
    if(at+(uint64_t)spc*sector>bytes)fail("cluster exceeds input");
    return disk+at;
}
static uint32_t get(uint32_t n) {
    if(n>=clusters+2)fail("invalid FAT index");
    if(kind==12) { uint32_t v=r16(table+n+n/2);return n&1?v>>4:v&0xfff; }
    return kind==16?r16(table+n*2):r32(table+n*4)&0x0fffffff;
}
static void put(uint32_t n,uint32_t value) {
    if(n<2 || n>=clusters+2)fail("invalid FAT write");
    if(kind==12) {
        uint8_t *p=table+n+n/2;uint32_t v=r16(p);
        w16(p,n&1?(v&15)|((value&0xfff)<<4):(v&0xf000)|(value&0xfff));
    } else if(kind==16)w16(table+n*2,(uint16_t)value);
    else w32(table+n*4,(r32(table+n*4)&0xf0000000)|(value&0x0fffffff));
}
static uint32_t terminal(void) { return kind==12?0xfff:kind==16?0xffff:0x0fffffff; }
static int end(uint32_t n) { return n>=(kind==12?0xff8:kind==16?0xfff8:0x0ffffff8); }
typedef struct { uint32_t *ids,count; } CHAIN;
static CHAIN chain(uint32_t start) {
    CHAIN c={calloc(clusters,sizeof(uint32_t)),0};if(!c.ids)fail("out of memory");
    for(uint32_t n=start;;) {
        if(n<2 || n>=clusters+2 || used[n])fail("invalid or overlapping FAT chain");
        used[n]=1;c.ids[c.count++]=n;
        uint32_t next=get(n);if(end(next))break;
        n=next;
    }
    return c;
}
static uint8_t *directory_entry(CHAIN *c,int root,uint32_t index) {
    if(root && kind!=32) {
        if(index>=root_entries)return NULL;
        return disk+root_at+index*32;
    }
    uint32_t per=spc*sector/32;
    if(index/per>=c->count)return NULL;
    return block(c->ids[index/per])+(index%per)*32;
}
static void walk(uint32_t first,int root,int clear,unsigned depth) {
    if(depth>16)fail("directory nesting exceeds limit");
    CHAIN c={NULL,0};if(!root || kind==32)c=chain(first);
    uint32_t long_first=0,long_count=0;
    for(uint32_t i=0;;i++) {
        uint8_t *e=directory_entry(&c,root,i);
        if(!e || e[0]==0)break;
        if(e[0]==0xe5) { long_count=0;continue; }
        if(e[11]==15) { if(!long_count)long_first=i;long_count++;if(long_count>20)fail("invalid long filename");continue; }
        if((e[11]&8) || e[0]=='.') { long_count=0;continue; }
        uint32_t start=r16(e+26);if(kind==32)start|=(uint32_t)r16(e+20)<<16;
        int remove=clear || (editing && root && (!memcmp(e,"EFI        ",11) || !memcmp(e,"EFISP      ",11)));
        if(e[11]&16)walk(start,0,remove,depth+1);
        else if(start) {
            CHAIN f=chain(start);
            if((uint64_t)f.count*spc*sector<r32(e+28))fail("file exceeds cluster chain");
            if(remove)for(uint32_t j=0;j<f.count;j++)put(f.ids[j],0);
            free(f.ids);
        } else if(r32(e+28))fail("file has no data chain");
        if(remove && !clear) {
            e[0]=0xe5;
            for(uint32_t j=0;j<long_count;j++)directory_entry(&c,root,long_first+j)[0]=0xe5;
        }
        long_count=0;
    }
    if(clear)for(uint32_t i=0;i<c.count;i++)put(c.ids[i],0);
    free(c.ids);
}
static uint32_t allocate(void) {
    for(uint32_t n=2;n<clusters+2;n++)if(get(n)==0) {
        put(n,terminal());memset(block(n),0,spc*sector);return n;
    }
    fail("not enough free FAT clusters");return 0;
}
static uint32_t add(uint8_t *e,const char *name,int directory,const uint8_t *data,uint32_t size) {
    uint32_t start=allocate(),n=start,at=0;
    while(at<size) {
        uint32_t count=size-at;if(count>spc*sector)count=spc*sector;
        if(data)memcpy(block(n),data+at,count);
        at+=count;
        if(at<size) { uint32_t next=allocate();put(n,next);n=next; }
    }
    memset(e,0,32);memcpy(e,name,11);e[11]=directory?16:32;
    w16(e+16,33);w16(e+18,33);w16(e+24,33);
    w16(e+20,(uint16_t)(start>>16));w16(e+26,(uint16_t)start);w32(e+28,directory?0:size);
    return start;
}
static uint8_t *free_root_entry(CHAIN *root) {
    for(uint32_t i=0;;i++) {
        uint8_t *e=directory_entry(root,1,i);
        if(!e)fail("root directory has no free entry");
        if(!e[0] || e[0]==0xe5)return e;
    }
}
static int saved_records(const uint8_t *data) {
    unsigned found=0;
    for(unsigned slot=0;slot<3;slot++) {
        const uint8_t *p=data+slot*1024;
        unsigned size=0;
        while(size<1024 && p[size]) {
            if(p[size]<0x20 || p[size]>0x7e)return 0;
            size++;
        }
        if(size==1024)return 0;
        for(unsigned i=size;i<1024;i++)if(p[i])return 0;
        if(!size)continue;
        if(!slot) {
            if(size==8 && (!memcmp(p,"SFBL3|zh",8) || !memcmp(p,"SFBL3|en",8))) { found++;continue; }
            if(size!=45 || (memcmp(p,"SFBL2|zh|",9) && memcmp(p,"SFBL2|en|",9)))return 0;
            for(unsigned i=9;i<size;i++) {
                if(i==17 || i==22 || i==27 || i==32) { if(p[i]!='-')return 0; }
                else if(!((p[i]>='0' && p[i]<='9') || (p[i]>='a' && p[i]<='f') || (p[i]>='A' && p[i]<='F')))return 0;
            }
        } else {
            if(size<6 || memcmp(p,"SFB1|",5))return 0;
            const uint8_t *path=memchr(p+5,'|',size-5);
            if(!path || path-p-5>=48 || path+1>=p+size || path[1]!='\\')return 0;
            const uint8_t *name=memchr(path+1,'|',(size_t)(p+size-path-1));
            if(!name || name-path-1>=256 || p+size-name-1>=96 || memchr(name+1,'|',(size_t)(p+size-name-1)))return 0;
        }
        found++;
    }
    return found!=0;
}
static int deleted_data(const uint8_t *entry,uint8_t *out,uint32_t size) {
    uint32_t count=(size+spc*sector-1)/(spc*sector),start=r16(entry+26),n=start,at=0;
    uint32_t ids[6];
    if(!count || count>6 || start<2 || start>=clusters+2)return 0;
    int released=get(start)==0;
    for(uint32_t i=0;i<count;i++) {
        if(n<2 || n>=clusters+2 || used[n])return 0;
        for(uint32_t j=0;j<i;j++)if(ids[j]==n)return 0;
        ids[i]=n;
        uint32_t next=get(n),amount=size-at;
        if(amount>spc*sector)amount=spc*sector;
        if(released) { if(next!=0)return 0;next=n+1; }
        else if(i+1==count) { if(!end(next))return 0; }
        memcpy(out+at,block(n),amount);at+=amount;n=next;
    }
    return 1;
}
static int deleted_settings(CHAIN *root,uint8_t *out) {
    uint8_t candidate[3072];int found=0;
    for(uint32_t i=0;;i++) {
        uint8_t *e=directory_entry(root,1,i);if(!e || !e[0])break;
        if(e[0]!=0xe5 || memcmp(e+1,"ETTINGSBIN",10) || (e[11]&24) || e[11]==15 || r32(e+28)!=sizeof(candidate))continue;
        if(!deleted_data(e,candidate,sizeof(candidate)) || !saved_records(candidate))continue;
        if(found && memcmp(out,candidate,sizeof(candidate)))fail("conflicting deleted settings records");
        memcpy(out,candidate,sizeof(candidate));found=1;
    }
    return found;
}
static void dots(uint32_t self,uint32_t parent) {
    uint8_t *p=block(self);memcpy(p,".          ",11);p[11]=16;
    w16(p+20,(uint16_t)(self>>16));w16(p+26,(uint16_t)self);
    p+=32;memcpy(p,"..         ",11);p[11]=16;
    w16(p+20,(uint16_t)(parent>>16));w16(p+26,(uint16_t)parent);
}
static void new_directory(const char *path) {
#ifdef _WIN32
    if(_mkdir(path))fail("cannot create new export directory");
#else
    if(mkdir(path,0700))fail("cannot create new export directory");
#endif
}
static char *child_path(const char *parent,const char *name) {
    if(!*name || !strcmp(name,".") || !strcmp(name,"..") || strchr(name,'/') || strchr(name,'\\'))fail("invalid exported filename");
    size_t a=strlen(parent),b=strlen(name),n=a+b+2;if(n>4096)fail("export path is too long");
    char *p=malloc(n);if(!p)fail("out of memory");memcpy(p,parent,a);p[a]='/';memcpy(p+a+1,name,b+1);return p;
}
static void export_directory(uint32_t first,int root,const char *path,unsigned depth) {
    if(depth>16)fail("export nesting exceeds limit");
    CHAIN c={NULL,0};if(!root || kind==32)c=chain(first);
    uint16_t longname[260];unsigned pending=0,lfn=0;uint8_t checksum=0;
    for(uint32_t i=0;;i++) {
        uint8_t *e=directory_entry(&c,root,i);if(!e || !e[0])break;
        if(e[0]==0xe5) { pending=0;lfn=0;continue; }
        if(e[11]==15) {
            unsigned order=e[0]&31;
            if(e[0]&0x40) { pending=order;lfn=1;checksum=e[13];for(unsigned k=0;k<260;k++)longname[k]=0xffff; }
            if(!order || order>20 || order!=pending || checksum!=e[13])fail("invalid export long filename");
            unsigned at=(order-1)*13;
            for(unsigned j=0;j<13;j++)longname[at+j]=r16(e+(j<5?1+j*2:j<11?14+(j-5)*2:28+(j-11)*2));
            pending--;continue;
        }
        if((e[11]&8) || e[0]=='.') { pending=0;lfn=0;continue; }
        char name[1041];unsigned used_name=0;
        if(pending)fail("incomplete export long filename");
        if(lfn) {
            uint8_t sum=0;for(unsigned j=0;j<11;j++)sum=(uint8_t)(((sum&1)<<7)+(sum>>1)+e[j]);
            if(sum!=checksum)fail("export filename checksum differs");
            for(unsigned j=0;j<260 && longname[j] && longname[j]!=0xffff;j++) {
                uint32_t ch=longname[j];
                if(ch>=0xd800 && ch<=0xdbff) {
                    if(j+1>=260 || longname[j+1]<0xdc00 || longname[j+1]>0xdfff)fail("invalid export Unicode");
                    ch=0x10000+((ch-0xd800)<<10)+(longname[++j]-0xdc00);
                } else if(ch>=0xdc00 && ch<=0xdfff)fail("invalid export Unicode");
                if(ch<0x80)name[used_name++]=(char)ch;
                else if(ch<0x800) { name[used_name++]=(char)(0xc0|(ch>>6));name[used_name++]=(char)(0x80|(ch&63)); }
                else if(ch<0x10000) { name[used_name++]=(char)(0xe0|(ch>>12));name[used_name++]=(char)(0x80|((ch>>6)&63));name[used_name++]=(char)(0x80|(ch&63)); }
                else { name[used_name++]=(char)(0xf0|(ch>>18));name[used_name++]=(char)(0x80|((ch>>12)&63));name[used_name++]=(char)(0x80|((ch>>6)&63));name[used_name++]=(char)(0x80|(ch&63)); }
            }
        } else {
            for(unsigned j=0;j<8 && e[j]!=' ';j++)name[used_name++]=(char)e[j];
            if(e[8]!=' ') { name[used_name++]='.';for(unsigned j=8;j<11 && e[j]!=' ';j++)name[used_name++]=(char)e[j]; }
        }
        name[used_name]=0;lfn=0;checksum=0;
        if(root) {
            if(!memcmp(e,"EFI        ",11))strcpy(name,"EFI");
            else if(!memcmp(e,"EFISP      ",11))strcpy(name,"efisp");
            else continue;
        }
        char *target=child_path(path,name);
        uint32_t start=r16(e+26);if(kind==32)start|=(uint32_t)r16(e+20)<<16;
        if(e[11]&16) { new_directory(target);export_directory(start,0,target,depth+1); }
        else {
            FILE *f=hawi_output(target);if(!f)fail("cannot create exported file");
            uint32_t left=r32(e+28);
            if(left) {
                CHAIN data=chain(start);
                for(uint32_t j=0;j<data.count && left;j++) {
                    uint32_t amount=left<spc*sector?left:spc*sector;
                    if(fwrite(block(data.ids[j]),1,amount,f)!=amount)fail("export write failed");
                    left-=amount;
                }
                free(data.ids);if(left)fail("exported file chain is incomplete");
            }
            if(fclose(f))fail("export close failed");
        }
        free(target);
    }
    free(c.ids);
}
static int volume_geometry(const char *path) {
    uint8_t b[512];FILE *f=fopen(path,"rb");if(!f)fail("cannot read volume header");
    if(fread(b,1,sizeof(b),f)!=sizeof(b) || fclose(f))fail("volume header read failed");
    uint32_t ss=r16(b+11),cluster=b[13],res=r16(b+14),nf=b[16],entries=r16(b+17);
    uint32_t total=r16(b+19),fat=r16(b+22);if(!total)total=r32(b+32);if(!fat)fat=r32(b+36);
    if((ss!=512 && ss!=1024 && ss!=2048 && ss!=4096) || !cluster || cluster>128 ||
       (cluster&(cluster-1)) || (uint64_t)cluster*ss>65536 || !res || nf!=2 || !fat ||
       b[510]!=0x55 || b[511]!=0xaa || !total)fail("invalid volume geometry");
    uint64_t metadata=(uint64_t)res+(uint64_t)nf*fat+((uint64_t)entries*32+ss-1)/ss;
    if(metadata>=total || (uint64_t)total*ss>256u*1024*1024)fail("unsupported volume geometry");
    uint64_t count=(total-metadata)/cluster;
    uint32_t bits=count<4085?12:count<65525?16:32;
    uint64_t capacity=bits==12?((count+2)*3+1)/2:(count+2)*(bits/8);
    if(!count || capacity>(uint64_t)fat*ss || (bits==32 && entries) || (bits!=32 && !entries))fail("invalid volume FAT capacity");
    printf("%u %u %llu %llu\n",ss,ss*cluster,(unsigned long long)count,(unsigned long long)total*ss);
    return 0;
}
typedef struct { int fixed; uint32_t cluster; } FATDIR;

static uint32_t chain_next(uint32_t n) { uint32_t v=get(n); return end(v)?0:v; }
static uint8_t *dir_slot(const FATDIR *d,uint32_t index) {
    if(d->fixed) {
        if(index>=root_entries)return NULL;
        return disk+root_at+index*32;
    }
    uint32_t per=spc*sector/32,c=d->cluster,skip=index/per,off=index%per;
    while(skip--) { c=chain_next(c); if(!c)return NULL; }
    if(c<2 || c>=clusters+2)return NULL;
    return block(c)+off*32;
}
static uint32_t dir_capacity(const FATDIR *d) {
    if(d->fixed)return root_entries;
    uint32_t per=spc*sector/32,count=0;
    for(uint32_t c=d->cluster;c;c=chain_next(c))count++;
    return count*per;
}
static FATDIR root_dir(void) {
    FATDIR d;
    d.fixed=kind!=32;
    d.cluster=kind==32?r32(disk+44):0;
    return d;
}
static uint32_t dir_find_slots(const FATDIR *d,uint32_t need) {
    uint32_t capacity=dir_capacity(d),per=d->fixed?0:spc*sector/32,run=0,start=0;
    for(uint32_t i=0;i<capacity;i++) {
        uint8_t *e=dir_slot(d,i);
        if(!e)return 0xffffffffu;
        if(per && i%per==0)run=0;
        if(!e[0] || e[0]==0xe5) {
            if(!run)start=i;
            if(++run==need)return start;
        } else run=0;
    }
    return 0xffffffffu;
}
static uint32_t dir_find_dir(const FATDIR *d,const uint8_t short11[11]) {
    uint32_t capacity=dir_capacity(d);
    for(uint32_t i=0;i<capacity;i++) {
        uint8_t *e=dir_slot(d,i);
        if(!e || !e[0])break;
        if(e[0]==0xe5 || e[11]==15 || !(e[11]&16))continue;
        if(!memcmp(e,short11,11)) {
            uint32_t n=r16(e+26);
            if(kind==32)n|=(uint32_t)r16(e+20)<<16;
            if(n>=2 && n<clusters+2)return n;
            fail("directory has an invalid cluster");
        }
    }
    return 0;
}
static int name_char_ok(unsigned char c) {
    if((c>='A'&&c<='Z') || (c>='0'&&c<='9'))return 1;
    return c && strchr("$%'-_@~`!(){}^#&",(int)c)!=NULL;
}
static uint8_t lfn_sum(const uint8_t short11[11]) {
    uint8_t sum=0;
    for(unsigned i=0;i<11;i++)sum=(uint8_t)(((sum&1)<<7)+(sum>>1)+short11[i]);
    return sum;
}
static int short_used(const FATDIR *d,const uint8_t short11[11]) {
    uint32_t capacity=dir_capacity(d);
    for(uint32_t i=0;i<capacity;i++) {
        uint8_t *e=dir_slot(d,i);
        if(!e || !e[0])break;
        if(e[0]==0xe5 || e[11]==15)continue;
        if(!memcmp(e,short11,11))return 1;
    }
    return 0;
}
static void make_short_name(const FATDIR *d,const char *name,uint8_t short11[11],int *needs_lfn) {
    char base[256],ext[256],upbase[256],upext[256],sbase[256],sext[256],upper[520];
    size_t length=strlen(name);
    if(length==0 || length>200)fail("invalid file name");
    const char *dot=strrchr(name,'.');
    size_t bl=dot?(size_t)(dot-name):length,el=dot?strlen(dot+1):0;
    if(bl>120 || el>120)fail("invalid file name");
    for(size_t i=0;i<bl;i++)base[i]=name[i];
    base[bl]=0;
    for(size_t i=0;i<el;i++)ext[i]=dot[1+i];
    ext[el]=0;
    for(size_t i=0;i<bl;i++) {
        unsigned char c=(unsigned char)base[i];
        upbase[i]=(char)((c>='a'&&c<='z')?c-32:c);
        sbase[i]=name_char_ok((unsigned char)upbase[i])?upbase[i]:'_';
    }
    upbase[bl]=0;sbase[bl]=0;
    for(size_t i=0;i<el;i++) {
        unsigned char c=(unsigned char)ext[i];
        upext[i]=(char)((c>='a'&&c<='z')?c-32:c);
        sext[i]=name_char_ok((unsigned char)upext[i])?upext[i]:'_';
    }
    upext[el]=0;sext[el]=0;
    size_t sel=el>3?3:el;
    sext[sel]=0;
    upper[0]=0;
    if(el<=3) {
        if(el)snprintf(upper,sizeof upper,"%s.%s",upbase,upext);
        else snprintf(upper,sizeof upper,"%s",upbase);
    }
    uint8_t cand[11];
    int exact=bl>=1 && bl<=8 && el<=3 && !strchr(base,'.') && !strcmp(sbase,upbase) && !strcmp(sext,upext);
    if(exact) {
        memset(cand,' ',11);
        memcpy(cand,sbase,bl);
        memcpy(cand+8,sext,sel);
        if(!short_used(d,cand)) {
            memcpy(short11,cand,11);
            *needs_lfn=strcmp(name,upper)!=0;
            return;
        }
    }
    char prefix[8];
    size_t pl=strlen(sbase)>6?6:strlen(sbase);
    memcpy(prefix,sbase,pl);prefix[pl]=0;
    for(int n=1;n<10000;n++) {
        char tail[8],stem[9];
        snprintf(tail,sizeof tail,"~%d",n);
        size_t tl=strlen(tail),stemlen=pl;
        if(stemlen+tl>8)stemlen=8-tl;
        memcpy(stem,prefix,stemlen);memcpy(stem+stemlen,tail,tl+1);
        memset(cand,' ',11);
        memcpy(cand,stem,strlen(stem));
        memcpy(cand+8,sext,sel);
        if(!short_used(d,cand)) { memcpy(short11,cand,11); *needs_lfn=1; return; }
    }
    fail("cannot allocate a short file name");
}
static void dir_write_lfn(uint8_t *e,const char *name,const uint8_t short11[11],unsigned order,unsigned total) {
    static const unsigned off[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};
    size_t length=strlen(name);
    unsigned base=(order-1)*13;
    memset(e,0,32);
    e[0]=(uint8_t)(order|(order==total?0x40:0));
    e[11]=15;e[12]=0;e[13]=lfn_sum(short11);
    for(unsigned j=0;j<13;j++) {
        size_t at=base+j;
        uint16_t ch=at<length?(uint8_t)name[at]:(at==length?0:0xffff);
        w16(e+off[j],ch);
    }
}
static uint32_t write_data(const uint8_t *data,uint32_t size) {
    uint32_t first=allocate(),n=first,at=0;
    while(at<size) {
        uint32_t count=size-at;if(count>spc*sector)count=spc*sector;
        if(data)memcpy(block(n),data+at,count);
        at+=count;
        if(at<size) { uint32_t next=allocate();put(n,next);n=next; }
    }
    return first;
}
static void dir_add_file(FATDIR *d,const char *name,const uint8_t *data,uint32_t size) {
    uint8_t short11[11];int lfn=0;
    make_short_name(d,name,short11,&lfn);
    unsigned total=lfn?(unsigned)((strlen(name)+12)/13):0;
    uint32_t start=dir_find_slots(d,total+1);
    if(start==0xffffffffu)fail("directory has no room for the new file");
    for(unsigned k=0;k<total;k++) {
        uint8_t *e=dir_slot(d,start+k);
        if(!e)fail("directory entry is outside the volume");
        dir_write_lfn(e,name,short11,total-k,total);
    }
    uint8_t *e=dir_slot(d,start+total);
    if(!e)fail("directory entry is outside the volume");
    uint32_t first=write_data(data,size);
    memset(e,0,32);
    memcpy(e,short11,11);e[11]=32;
    w16(e+16,33);w16(e+18,33);w16(e+24,33);
    w16(e+20,(uint16_t)(first>>16));w16(e+26,(uint16_t)first);
    w32(e+28,size);
}
static uint32_t dir_add_subdir(FATDIR *parent,const char *name,uint32_t parent_cluster) {
    if(!*name || strlen(name)>8 || strchr(name,'.'))fail("directory name must be a short 8.3 name");
    uint8_t short11[11];memset(short11,' ',11);
    for(size_t i=0;i<strlen(name);i++) {
        unsigned char c=(unsigned char)name[i];
        if(c>='a'&&c<='z')c-=32;
        if(!name_char_ok(c))fail("invalid directory name");
        short11[i]=c;
    }
    uint32_t existing=dir_find_dir(parent,short11);
    if(existing)return existing;
    uint32_t start=dir_find_slots(parent,1);
    if(start==0xffffffffu)fail("directory has no room for a subdirectory");
    uint8_t *e=dir_slot(parent,start);
    if(!e)fail("directory entry is outside the volume");
    uint32_t cluster=add(e,(const char *)short11,1,NULL,0);
    dots(cluster,parent_cluster);
    return cluster;
}
static void add_path_file(FATDIR *rootd,const char *path,const uint8_t *data,uint32_t size) {
    char copy[512];
    if(strlen(path)>=sizeof(copy))fail("destination path is too long");
    strcpy(copy,path);
    FATDIR current=*rootd;
    uint32_t current_cluster=rootd->cluster;
    char *part=copy;
    for(;;) {
        char *slash=strchr(part,'/');
        if(!slash)break;
        *slash=0;
        if(!*part || !strcmp(part,".") || !strcmp(part,".."))fail("invalid destination path");
        uint32_t child=dir_add_subdir(&current,part,current_cluster);
        current.fixed=0;current.cluster=child;current_cluster=child;
        part=slash+1;
    }
    if(!*part || !strcmp(part,".") || !strcmp(part,".."))fail("invalid destination path");
    dir_add_file(&current,part,data,size);
}
static void check_efi(const uint8_t *data,uint32_t size) {
    uint32_t pe=r32(data+60);
    if(size<512 || memcmp(data,"MZ",2) || pe>size-96 || memcmp(data+pe,"PE\0\0",4) || r16(data+pe+4)!=0xaa64 ||
       r16(data+pe+24)!=0x20b || r16(data+pe+92)!=10)fail("expected AArch64 EFI application");
}
int hawi_update_menu(int argc,char **argv) {
    if(argc==3 && !strcmp(argv[1],"geometry"))return volume_geometry(argv[2]);
    int check=argc==3 && !strcmp(argv[1],"check-settings");
    int repair=argc==4 && !strcmp(argv[1],"repair-settings");
    int exporting=argc==4 && !strcmp(argv[1],"export-boot");
    editing=!check && !repair && !exporting;
    if(!check && !repair && !exporting && (argc<7 || strcmp(argv[1],"qmcs"))) {
        fprintf(stderr,"Usage: %s settings <new-output>\n       %s check-settings <image>\n       %s repair-settings <image> <new-output>\n       %s geometry <volume>\n       %s export-boot <image> <new-directory>\n       %s check-pe <file>\n       %s qmcs <original-image> <block-bytes> <new-output> <destination-path>=<source-file>...\n",argv[0],argv[0],argv[0],argv[0],argv[0],argv[0],argv[0]);return 1;
    }
    disk=read_file(argv[2],&bytes);sector=r16(disk+11);spc=disk[13];reserved=r16(disk+14);copies=disk[16];
    root_entries=r16(disk+17);fat_sectors=r16(disk+22);
    uint32_t total=r16(disk+19);if(!total)total=r32(disk+32);
    char *tail="";errno=0;unsigned long expected=(check || repair)?512:exporting?sector:strtoul(argv[3],&tail,10);
    if(errno || *tail || (sector!=512 && sector!=1024 && sector!=2048 && sector!=4096) || expected!=sector ||
       !spc || spc>128 || (spc&(spc-1)) || (uint64_t)spc*sector>65536 || !reserved || copies!=2 ||
       disk[510]!=0x55 || disk[511]!=0xaa || (uint64_t)total*sector!=bytes)fail("unsupported FAT geometry or block size");
    if(!fat_sectors)fat_sectors=r32(disk+36);
    uint64_t root=(uint64_t)(reserved+(uint64_t)copies*fat_sectors)*sector;
    uint64_t data=root+((root_entries*32+sector-1)/sector)*sector;
    if(!fat_sectors || data>=bytes)fail("FAT metadata exceeds input");
    root_at=(uint32_t)root;data_at=(uint32_t)data;clusters=(bytes-data_at)/(spc*sector);
    kind=clusters<4085?12:clusters<65525?16:32;
    uint64_t needed=kind==12?((clusters+2)*3ull+1)/2:(clusters+2)*(uint64_t)(kind/8);
    if(needed>(uint64_t)fat_sectors*sector || (kind==32 && root_entries) || (kind!=32 && !root_entries))fail("invalid FAT capacity");
    table=disk+reserved*sector;
    if(memcmp(table,table+fat_sectors*sector,fat_sectors*sector))fail("FAT copies differ");
    used=calloc(clusters+2,1);if(!used)fail("out of memory");
    uint32_t root_cluster=kind==32?r32(disk+44):0;
    walk(root_cluster,1,0,0);
    if(exporting) {
        memset(used,0,clusters+2);new_directory(argv[3]);export_directory(root_cluster,1,argv[3],0);
        free(used);free(disk);puts("Boot files exported");return 0;
    }
    CHAIN root_chain={NULL,0};
    if(kind==32) {
        memset(used,0,clusters+2);root_chain=chain(root_cluster);
    }
    uint8_t *slot=NULL;
    for(uint32_t i=0;;i++) {
        uint8_t *e=directory_entry(&root_chain,1,i);if(!e)break;
        if(e[0]==0 || e[0]==0xe5) { slot=e;break; }
    }
    if(check || repair) {
        unsigned marker=0,settings=0,config=0;
        for(uint32_t i=0;;i++) {
            uint8_t *e=directory_entry(&root_chain,1,i);if(!e || !e[0])break;
            if(e[0]==0xe5 || e[11]==15)continue;
            if(!memcmp(e,"CONFIG     ",11) && (e[11]&16))config++;
            uint32_t n=r16(e+26);
            if(!memcmp(e,"STORE   ID ",11)) {
                if((e[11]&24) || r32(e+28)!=10 || !n || memcmp(block(n),"HAWISTORE1",10))fail("invalid settings marker");
                marker++;
            }
            if(!memcmp(e,"SETTINGSBIN",11)) {
                if((e[11]&24) || r32(e+28)!=3072 || !n)fail("invalid settings records");
                settings++;
            }
        }
        if(bytes<8u*1024*1024 || bytes>256u*1024*1024 || bytes%(8u*1024*1024))fail("unsupported settings image size");
        if(marker>1 || settings>1)fail("duplicate settings records");
        if(repair) {
            if(!marker || !settings) {
                int own=kind==16 && !memcmp(disk+3,"HAWI    ",8) &&
                    disk[38]==0x29 && r32(disk+39)==0x48574931 && !memcmp(disk+43,"HAWISET    ",11);
                if(!own && (kind!=16 || memcmp(disk+43,"HAWISET    ",11) || config!=1))fail("unrecognized legacy settings image");
            }
            uint8_t saved[3072];int recovered=0;
            if(!settings)recovered=deleted_settings(&root_chain,saved);
            if(!marker)add(free_root_entry(&root_chain),"STORE   ID ",0,(const uint8_t *)"HAWISTORE1",10);
            if(!settings)add(free_root_entry(&root_chain),"SETTINGSBIN",0,recovered?saved:NULL,3072);
            memcpy(table+fat_sectors*sector,table,fat_sectors*sector);
            FILE *out=hawi_output(argv[3]);if(!out)fail("output must be a new writable file");
            if(fwrite(disk,1,bytes,out)!=bytes || fclose(out))fail("output write failed");
            free(used);free(root_chain.ids);free(disk);puts("Settings records repaired; existing files preserved");return 0;
        }
        if(marker!=1 || settings!=1)fail("invalid settings image");
        free(used);free(root_chain.ids);free(disk);puts("Settings image valid");return 0;
    }
    if(!slot)fail("root directory has no free entry");
    FATDIR rootd=root_dir();
    for(int i=5;i<argc;i++) {
        char spec[512];
        if(strlen(argv[i])>=sizeof(spec))fail("destination path is too long");
        strcpy(spec,argv[i]);
        char *eq=strchr(spec,'=');
        if(!eq || eq==spec || !eq[1])fail("expected <destination-path>=<source-file>");
        *eq=0;
        uint32_t efi_bytes;uint8_t *efi_file=read_file(eq+1,&efi_bytes);
        check_efi(efi_file,efi_bytes);
        add_path_file(&rootd,spec,efi_file,efi_bytes);
        free(efi_file);
    }
    memcpy(table+fat_sectors*sector,table,fat_sectors*sector);
    if(kind==32) {
        uint32_t info=r16(disk+48),backup=r16(disk+50);
        for(unsigned i=0;i<2;i++) {
            uint32_t n=i?backup+info:info;
            if(n && n<reserved) {
                uint8_t *p=disk+n*sector;
                if(r32(p)==0x41615252 && r32(p+484)==0x61417272) { w32(p+488,0xffffffff);w32(p+492,0xffffffff); }
            }
        }
    }
    FILE *out=hawi_output(argv[4]);if(!out)fail("output must be a new writable file");
    if(fwrite(disk,1,bytes,out)!=bytes || fclose(out))fail("output write failed");
    free(used);free(root_chain.ids);free(disk);
    puts("Boot files updated; existing non-boot files preserved");return 0;
}
