/* Native tests execute the production parser and matching code. */
#include <timeros/platform.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Native adapters for allocation and interrupt exclusion. */
static int alloc_budget=-1;
static unsigned allocations;
void *kzalloc(size_t n) {
    if (!alloc_budget) return 0;
    if (alloc_budget>0) --alloc_budget;
    void *p=calloc(1,n); if (p) ++allocations; return p;
}
void kzfree(void *p) { if (p) { --allocations; free(p); } }
reg_t irq_save(void) { return 0; }
void irq_restore(reg_t s) { (void)s; }
int device_unregister(Device *d) { (void)d; return DEV_ENOTSUP; }
int device_destroy(Device *d) { (void)d; return DEV_ENOTSUP; }
static int validate(const PlatformDevice *p) {
    return p->driver->kind!=PLATFORM_UART && (p->base&3) ? DEV_EINVAL : 0;
}
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"FAIL %s:%d %s\n",__FILE__,__LINE__,#x); return 1; } } while(0)
static unsigned probes, controllers;
static int fail_kind=-1;
static int probe(PlatformDevice *p,const DtMatch *match)
{
    if (!match || p->match!=match) return DEV_EIO;
    if (p->driver->kind==PLATFORM_PLIC) ++controllers;
    else if (controllers!=1) return DEV_EIO;
    ++probes;
    return (int)p->driver->kind==fail_kind ? DEV_EIO : 0;
}
static const DtMatch plic_ids[]={{"riscv,plic0",0},{0,0}};
static const DtMatch uart_ids[]={{"ns16550a",0},{0,0}};
static const DtMatch software_ids[]={{"test,software",0},{0,0}};
static const PlatformDriver drivers[]={
    {.name="plic",.matches=plic_ids,.kind=PLATFORM_PLIC,.probe=probe,.validate=validate},
    {.name="uart",.matches=uart_ids,.kind=PLATFORM_UART,.probe=probe,.validate=validate},
    {.name="software",.matches=software_ids,.kind=PLATFORM_UART,.probe=probe},
};
int main(int argc,char **argv)
{
    REQUIRE(argc==4);
    static u8 blob[131072];
    FILE *file=fopen(argv[1],"rb"); REQUIRE(file);
    size_t size=fread(blob,1,sizeof(blob),file); fclose(file);
    int expected=atoi(argv[3]);
    REQUIRE(platform_probe_all()==DEV_ENOTREADY);
    int error=dt_load(blob,size);
    if (!strcmp(argv[2],"load")) { REQUIRE(error==expected); REQUIRE(!dt_tree()->root); puts("HOST_DT_PASS load"); return 0; }
    REQUIRE(error==0);
    REQUIRE(!dt_available(0));
    /* Mutation of the source must not invalidate strings or properties. */
    memset(blob,0xa5,size);
    REQUIRE(dt_tree()->root && dt_tree()->arena_bytes<=DT_ARENA_LIMIT);
    REQUIRE(dt_resolve_path("serial0:115200n8"));
    if (!strcmp(argv[2],"read")) {
        DtNode *node=dt_resolve_path("serial0");
        u64 addr,length; u32 value; const char *s;
        REQUIRE(!dt_get_reg(node,&addr,&length));
        REQUIRE(addr==0x123456789ULL && length==0x1000);
        REQUIRE(!dt_read_u32(node,"clock-frequency",&value) && value==3686400);
        REQUIRE(dt_read_u32_array(node,"reg",8,&value)==DEV_EINVAL);
        REQUIRE(dt_read_u32(node,"reg",&value)==DEV_EINVAL);
        REQUIRE(dt_read_u32(node,"absent",&value)==DEV_ENODEV);
        REQUIRE(!dt_read_bool(node,"absent"));
        REQUIRE(dt_read_bool(node,"empty"));
        REQUIRE(dt_read_string(node,"broken-string",&s)==DEV_EINVAL);
        REQUIRE(dt_read_u32(node,"broken-cell",&value)==DEV_EINVAL);
        REQUIRE(!dt_string_at(node,"compatible",1,&s) && !strcmp(s,"ns16550a"));
        puts("HOST_DT_PASS read"); return 0;
    }
    for(unsigned i=0;i<sizeof(drivers)/sizeof(*drivers);++i) REQUIRE(platform_driver_register(&drivers[i])==0);
    REQUIRE(platform_driver_register(0)==DEV_EINVAL);
    REQUIRE(platform_driver_register(&drivers[1])==DEV_EEXIST);
    PlatformDriver duplicate={.name="other",.matches=uart_ids,.kind=PLATFORM_UART,.probe=probe};
    REQUIRE(platform_driver_register(&duplicate)==DEV_EEXIST);
    unsigned baseline=allocations;
    if (!strcmp(argv[2],"alloc")) alloc_budget=expected;
    error=platform_prepare(0);
    alloc_budget=-1;
    if (!strcmp(argv[2],"alloc")) { REQUIRE(error==DEV_ENOMEM && allocations==baseline); REQUIRE(platform_probe_all()==DEV_ENOTREADY); puts("HOST_DT_PASS allocation-rollback"); return 0; }
    REQUIRE(error==expected);
    if (error) REQUIRE(platform_probe_all()==DEV_ENOTREADY);
    if (!error) {
        REQUIRE(platform_plic()->sources==127 && platform_plic()->context==1);
        unsigned bound=0;
        for(unsigned i=0;i<platform_device_count();++i) {
            PlatformDevice *p=platform_device_at(i);
            if(p->driver) ++bound;
        }
        if (!strcmp(argv[2],"required-probe-fail")) {
            fail_kind=PLATFORM_PLIC;
            REQUIRE(platform_probe_all()==DEV_EIO && probes==1);
            REQUIRE(platform_probe_all()==DEV_EIO && probes==1);
            puts("HOST_DT_PASS required-probe-fail"); return 0;
        }
        if (!strcmp(argv[2],"optional-probe-fail")) fail_kind=PLATFORM_UART;
        REQUIRE(!platform_probe_all());
        REQUIRE(controllers==1 && probes==bound);
        REQUIRE(!platform_probe_all() && probes==bound);
        REQUIRE(platform_driver_register(&drivers[0])==DEV_EEXIST);
        REQUIRE(platform_driver_unregister(&drivers[0])==DEV_EBUSY);
    }
    puts("HOST_DT_PASS prepare");
    return 0;
}
