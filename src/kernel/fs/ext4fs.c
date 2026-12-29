#include <kernel/fs.h>
#include <kernel/blkdev.h>
#include <kernel/heap.h>
#include <kernel/serial.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);

#define EIO 5
#define ENOENT 2
#define ENOMEM 12
#define EINVAL 22
#define ENOTDIR 20
#define EROFS 30
#define EISDIR 21

struct ext4_mount {
    struct blkdev blk;
    uint64_t part_lba;
    uint32_t block_size;
    uint32_t inodes_per_group;
    uint32_t inode_size;
    uint32_t blocks_per_group;
    uint32_t desc_size;
    uint64_t total_blocks;
    uint64_t gdt_block;
};

struct ext4_handle {
    uint32_t ino;
    uint64_t size;
    uint32_t mode;
    uint32_t extent_block; /* first block of extent/dir data (simple) */
};

static uint16_t rd16(const unsigned char *p){ return (uint16_t)(p[0] | (p[1]<<8)); }
static uint32_t rd32(const unsigned char *p){ return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); }

#define EXT2_BCACHE_N 256
struct ext2_bcache_entry { uint64_t block; uint8_t valid; uint8_t pad[7]; unsigned char data[1024]; };
static struct ext2_bcache_entry g_ext2_bcache[EXT2_BCACHE_N];

static int read_block(struct ext4_mount *m, uint64_t block, void *buf){
    if (m->block_size == 1024) {
        struct ext2_bcache_entry *e = &g_ext2_bcache[block % EXT2_BCACHE_N];
        if (e->valid && e->block == block) {
            memcpy(buf, e->data, 1024);
            return 0;
        }
        uint64_t lba = m->part_lba + (block * 2);
        if (m->blk.read(&m->blk, lba, 2, e->data) != 0) return -EIO;
        e->block = block; e->valid = 1;
        memcpy(buf, e->data, 1024);
        return 0;
    }
    uint64_t lba = m->part_lba + (block * (m->block_size/512));
    uint32_t count = m->block_size/512;
    if (m->blk.read(&m->blk, lba, count, buf) != 0) return -EIO;
    return 0;
}

static int write_block(struct ext4_mount *m, uint64_t block, const void *buf){
    if (m->block_size == 1024) {
        struct ext2_bcache_entry *e = &g_ext2_bcache[block % EXT2_BCACHE_N];
        if (e->valid && e->block == block) {
            memcpy(e->data, buf, 1024);
        }
        uint64_t lba = m->part_lba + (block * 2);
        if (m->blk.write(&m->blk, lba, 2, buf) != 0) return -EIO;
        e->block = block; e->valid = 1;
        return 0;
    }
    uint64_t lba = m->part_lba + (block * (m->block_size/512));
    uint32_t count = m->block_size/512;
    if (m->blk.write(&m->blk, lba, count, buf) != 0) return -EIO;
    return 0;
}

static int read_inode(struct ext4_mount *m, uint32_t ino, unsigned char *out){
    if(ino==0) return -EINVAL;
    uint32_t group = (ino-1)/m->inodes_per_group;
    uint32_t index = (ino-1)%m->inodes_per_group;
    unsigned char *blk = (unsigned char*)kmalloc(m->block_size);
    if(!blk) return -ENOMEM;
    uint64_t desc_block = m->gdt_block + (group * m->desc_size) / m->block_size;
    uint32_t desc_off = (group * m->desc_size) % m->block_size;
    if(read_block(m, desc_block, blk)!=0){ kfree(blk); return -EIO; }
    uint64_t inode_table = rd32(blk + desc_off + 8);
    /* ext4 64-bit low/high */
    if(m->desc_size >= 64) { uint64_t hi = rd32(blk + desc_off + 0x28); inode_table |= (hi<<32); }
    uint64_t inode_block = inode_table + (index * m->inode_size) / m->block_size;
    uint32_t inode_off = (index * m->inode_size) % m->block_size;
    if(read_block(m, inode_block, blk)!=0){ kfree(blk); return -EIO; }
    memcpy(out, blk + inode_off, m->inode_size < 256 ? m->inode_size : 256);
    kfree(blk);
    return 0;
}

/* extent walker (depth 0) or classic ext2 block map */
static int ext4_map_block(struct ext4_mount *m, const unsigned char *inode, uint32_t lblock, uint64_t *out_phys, unsigned char *scratch, unsigned char *scratch2){
    const unsigned char *eh = inode + 40; /* i_block */
    uint16_t magic = rd16(eh+0);
    uint16_t depth = rd16(eh+6);
    if(magic == 0xF30A) {
        uint16_t entries = rd16(eh+2);
        if(depth != 0) return -EINVAL; /* only leaf for now */
        const unsigned char *ex = eh + 12;
        for(uint16_t i=0;i<entries;i++){
            uint32_t ee_block = rd32(ex + i*12 + 0);
            uint16_t ee_len = rd16(ex + i*12 + 4);
            uint16_t ee_start_hi = rd16(ex + i*12 + 6);
            uint32_t ee_start_lo = rd32(ex + i*12 + 8);
            if(ee_len > 32768) ee_len = (uint16_t)(ee_len - 32768); /* unwritten */
            uint64_t start = ((uint64_t)ee_start_hi << 32) | ee_start_lo;
            if(lblock >= ee_block && lblock < ee_block + ee_len){ *out_phys = start + (lblock - ee_block); return 0; }
        }
        return -ENOENT;
    }
    /* classic ext2 block map: 12 direct + single + double indirect */
    uint32_t ptrs_per_block = m->block_size / 4;
    if (lblock < 12) {
        uint32_t b = rd32(inode + 40 + lblock*4);
        if (!b) { *out_phys = 0; return 0; } /* sparse hole */
        *out_phys = b; return 0;
    }
    lblock -= 12;
    if (lblock < ptrs_per_block) {
        uint32_t ind = rd32(inode + 40 + 12*4);
        if (!ind) { *out_phys = 0; return 0; }
        if (read_block(m, ind, scratch)!=0) return -EIO;
        uint32_t b = rd32(scratch + lblock*4);
        if(!b) { *out_phys = 0; return 0; } *out_phys=b; return 0;
    }
    lblock -= ptrs_per_block;
    if (lblock < ptrs_per_block * ptrs_per_block) {
        uint32_t dind = rd32(inode + 40 + 13*4);
        if (!dind) { *out_phys = 0; return 0; }
        if (read_block(m, dind, scratch)!=0) return -EIO;
        uint32_t ind = rd32(scratch + (lblock/ptrs_per_block)*4);
        if (!ind) { *out_phys = 0; return 0; }
        if (read_block(m, ind, scratch2)!=0) return -EIO;
        uint32_t b = rd32(scratch2 + (lblock%ptrs_per_block)*4);
        if(!b) { *out_phys = 0; return 0; } *out_phys=b; return 0;
    }
    return -EINVAL;
}

static int ext4_read_file(struct ext4_mount *m, const unsigned char *inode, uint64_t pos, void *buf, size_t len, size_t *out){
    uint64_t size = rd32(inode+4) | ((uint64_t)rd32(inode+108) << 32);
    if(pos >= size){ *out=0; return 0; }
    if(len > size - pos) len = (size_t)(size-pos);
    static unsigned char blk[4096];
    static unsigned char scratch[4096];
    static unsigned char scratch2[4096];
    uint32_t bs = m->block_size;
    if (bs > sizeof(blk)) return -EIO;
    size_t done=0;
    while(len>0){
        uint32_t lblock = (uint32_t)(pos / bs);
        uint32_t off = (uint32_t)(pos % bs);
        uint64_t phys=0;
        int rc = ext4_map_block(m, inode, lblock, &phys, scratch, scratch2);
        if(rc!=0) break;
        size_t n = bs - off; if(n>len) n=len;
        if (phys == 0) {
            memset((unsigned char*)buf+done, 0, n);
        } else {
            if(read_block(m, phys, blk)!=0) return -EIO;
            memcpy((unsigned char*)buf+done, blk+off, n);
        }
        done+=n; pos+=n; len-=n;
    }
    *out=done; return 0;
}

struct ext4_find_ctx { const char *want; uint32_t ino; int found; };
static int ext4_dir_cb(void *ctx, const char *name, uint64_t ino, uint8_t type){ (void)type;
    struct ext4_find_ctx *c=(struct ext4_find_ctx*)ctx;
    /* case sensitive */
    const char *a=name,*b=c->want; while(*a&&*a==*b){a++;b++;} if(*a==*b){ c->ino=(uint32_t)ino; c->found=1; return 1; }
    return 0;
}

static int ext4_readdir(struct ext4_mount *m, const unsigned char *inode, vfs_dentry_cb cb, void *ctx){
    uint64_t size = rd32(inode+4) | ((uint64_t)rd32(inode+108) << 32);
    unsigned char *blk=(unsigned char*)kmalloc(m->block_size);
    unsigned char *scratch=(unsigned char*)kmalloc(m->block_size);
    unsigned char *scratch2=(unsigned char*)kmalloc(m->block_size);
    if(!blk||!scratch||!scratch2){ if(blk)kfree(blk); if(scratch)kfree(scratch); if(scratch2)kfree(scratch2); return -ENOMEM; }
    uint64_t pos=0;
    while(pos < size){
        uint32_t lblock=(uint32_t)(pos/m->block_size);
        uint64_t phys=0; if(ext4_map_block(m,inode,lblock,&phys,scratch,scratch2)!=0) break;
        if(phys==0){ pos += m->block_size; continue; }
        if(read_block(m,phys,blk)!=0){ kfree(blk); kfree(scratch); kfree(scratch2); return -EIO; }
        uint32_t off=0;
        while(off + 8 <= m->block_size && pos+off < size){
            unsigned char *de = blk+off;
            uint32_t ino = rd32(de+0);
            uint16_t rec_len = rd16(de+4);
            uint8_t name_len = de[6];
            uint8_t file_type = de[7];
            if(rec_len < 8) break;
            if(ino!=0 && name_len>0 && name_len < 255){
                char name[256]; memcpy(name, de+8, name_len); name[name_len]=0;
                uint8_t t = (file_type==2)?DT_DIR:DT_REG;
                if(cb(ctx,name,ino,t)!=0){ kfree(blk); return 0; }
            }
            off += rec_len;
        }
        pos += m->block_size;
    }
    kfree(blk); return 0;
}

static int ext4_lookup_ino(struct ext4_mount *m, const char *rel, uint32_t *out_ino, unsigned char *out_inode){
    uint32_t cur_ino = 2; /* root */
    if(read_inode(m,cur_ino,out_inode)!=0) return -EIO;
    if(!rel || !rel[0] || (rel[0]=='/' && rel[1]==0)){ *out_ino=cur_ino; return 0; }
    const char *p=rel;
    while(*p=='/') p++;
    while(*p){
        char comp[64]; size_t ci=0; while(*p && *p!='/' && ci+1<sizeof(comp)) comp[ci++]=*p++; comp[ci]=0; while(*p=='/') p++;
        struct ext4_find_ctx fc; memset(&fc,0,sizeof(fc)); fc.want=comp;
        if(ext4_readdir(m,out_inode,ext4_dir_cb,&fc)!=0 || !fc.found) return -ENOENT;
        cur_ino = fc.ino;
        if(read_inode(m,cur_ino,out_inode)!=0) return -EIO;
        uint16_t mode = rd16(out_inode+0);
        int is_dir = ((mode & 0xF000) == 0x4000);
        if(*p && !is_dir) return -ENOTDIR;
    }
    *out_ino=cur_ino; return 0;
}

/* VFS glue */
static int ext4_vfs_read(struct file *f, void *buf, size_t len, size_t *out){
    struct ext4_handle *h=(struct ext4_handle*)f->ino->data; struct ext4_mount *m=(struct ext4_mount*)f->ino->mnt->data;
    unsigned char inode[256]; if(read_inode(m,h->ino,inode)!=0) return -EIO;
    int rc=ext4_read_file(m,inode,f->pos,buf,len,out); if(rc==0) f->pos += *out; return rc;
}
static int ext4_vfs_write(struct file *f,const void*buf,size_t len,size_t*out){
    struct ext4_handle *h=(struct ext4_handle*)f->ino->data; struct ext4_mount *m=(struct ext4_mount*)f->ino->mnt->data;
    if(!h || ((h->mode & 0xF000) == 0x4000)) return -EISDIR;
    unsigned char inode[256]; if(read_inode(m,h->ino,inode)!=0) return -EIO;
    uint64_t fsize = rd32(inode+4) | ((uint64_t)rd32(inode+108) << 32);
    if(f->pos >= fsize){ *out=0; return 0; }
    if(len > fsize - f->pos) len = (size_t)(fsize - f->pos);
    static unsigned char blk[65536];
    static unsigned char scratch[65536];
    static unsigned char scratch2[65536];
    uint32_t bs = m->block_size;
    if (bs > sizeof(blk)) return -EIO;
    size_t done=0;
    while(len>0){
        uint32_t lblock = (uint32_t)(f->pos / bs);
        uint32_t off = (uint32_t)(f->pos % bs);
        uint64_t phys=0;
        int rc = ext4_map_block(m, inode, lblock, &phys, scratch, scratch2);
        if(rc!=0 || phys==0) break;
        size_t n = bs - off; if(n>len) n=len;
        if(read_block(m, phys, blk)!=0) return -EIO;
        memcpy(blk+off, (const unsigned char*)buf+done, n);
        if(write_block(m, phys, blk)!=0) return -EIO;
        done+=n; f->pos+=n; len-=n;
    }
    *out=done; return 0;
}
static int ext4_vfs_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx){
    struct ext4_handle *h=(struct ext4_handle*)ino->data; struct ext4_mount *m=(struct ext4_mount*)ino->mnt->data;
    unsigned char inode[256]; if(read_inode(m,h->ino,inode)!=0) return -EIO;
    return ext4_readdir(m,inode,cb,ctx);
}
static void ext4_destroy(struct inode *ino){ kfree(ino->data); kfree(ino); }

static const struct inode_ops ext4_file_ops = { .read=ext4_vfs_read,.write=ext4_vfs_write,.readdir=NULL,.truncate=NULL,.llseek=NULL,.release=NULL,.destroy=ext4_destroy };
static const struct inode_ops ext4_dir_ops  = { .read=NULL,.write=ext4_vfs_write,.readdir=ext4_vfs_readdir,.truncate=NULL,.llseek=NULL,.release=NULL,.destroy=ext4_destroy };

static struct inode *ext4_vfs_lookup(struct mount *mnt, const char *rel, int create, uint32_t mode){
    (void)create;(void)mode;
    struct ext4_mount *m=(struct ext4_mount*)mnt->data; unsigned char inode[256]; uint32_t ino=0;
    if(ext4_lookup_ino(m,rel,&ino,inode)!=0) return NULL;
    uint16_t imode = rd16(inode+0);
    int is_dir = ((imode & 0xF000) == 0x4000);
    uint64_t size = rd32(inode+4) | ((uint64_t)rd32(inode+108)<<32);
    struct ext4_handle *h=(struct ext4_handle*)kmalloc(sizeof(*h)); if(!h) return NULL;
    h->ino=ino; h->size=size; h->mode=imode; h->extent_block=0;
    return inode_new(is_dir?INODE_DIR:INODE_FILE, (uint32_t)(imode & 07777), size, 0, is_dir?&ext4_dir_ops:&ext4_file_ops, h, mnt, 0);
}
static int ext4_ro(struct mount*m,const char*rel){(void)m;(void)rel; return -EROFS;}
static int ext4_ro_mkdir(struct mount*m,const char*rel,uint32_t mode){(void)m;(void)rel;(void)mode; return -EROFS;}
static int ext4_ro_rename(struct mount*m,const char*a,const char*b){(void)m;(void)a;(void)b; return -EROFS;}
static const struct mount_ops ext4_mount_ops = { .lookup=ext4_vfs_lookup,.mkdir=ext4_ro_mkdir,.unlink=ext4_ro,.rename=ext4_ro_rename,.symlink=NULL };

int ext4_probe_and_mount(struct blkdev *blk, uint64_t part_lba){
    struct ext4_mount *m=(struct ext4_mount*)kzalloc(sizeof(*m)); if(!m) return -1;
    m->blk = *blk;
    m->part_lba = part_lba;
    unsigned char sbsec[1024];
    uint64_t sb_lba = part_lba + 2; /* superblock at byte 1024 */
    if(m->blk.read(&m->blk,sb_lba,2,sbsec)!=0){ kfree(m); return -1; }
    uint16_t magic = rd16(sbsec+56);
    if(magic != 0xEF53){ kfree(m); return -1; }
    uint32_t log_block = rd32(sbsec+24);
    m->block_size = 1024u << log_block;
    if(m->block_size < 1024 || m->block_size > 65536){ kfree(m); return -1; }
    m->inodes_per_group = rd32(sbsec+40);
    m->blocks_per_group = rd32(sbsec+32);
    m->inode_size = rd16(sbsec+88); if(m->inode_size < 128) m->inode_size = 128;
    m->desc_size = rd16(sbsec+254); if(m->desc_size == 0) m->desc_size = 32;
    m->total_blocks = rd32(sbsec+4);
    m->gdt_block = (m->block_size==1024)?2:1;
    uint32_t incompat = rd32(sbsec+96);
    serial_write("[ext4] superblock found bs="); serial_write_dec64(m->block_size);
    serial_write(" inodesz="); serial_write_dec64(m->inode_size);
    serial_write(" incompat=0x"); serial_write_hex64(incompat);
    serial_write("\n");
    struct mount *mnt = vfs_register_mount("/mnt", &ext4_mount_ops, NULL, m, 1);
    if(!mnt){ kfree(m); return -1; }
    serial_write("[ext4] mounted /mnt (ro)\n");
    return 0;
}
