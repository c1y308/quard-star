#include <timeros/os.h>
BoardPlic board_plic;
static Device *console;
static DtNode *console_node;
static int plic_probe(PlatformDevice *p,const DtMatch *match) { (void)p; (void)match; irq_init(); return 0; }
static int plic_validate(const PlatformDevice *p) {
    return p->base && !(p->base&3) && platform_resource(p,RESOURCE_MMIO,0) &&
           !platform_resource(p,RESOURCE_MMIO,1) ? 0 : DEV_EINVAL;
}
static const DtMatch plic_matches[]={{"riscv,plic0",0},{0,0}};
static const PlatformDriver plic_driver={.name="plic",.matches=plic_matches,.kind=PLATFORM_PLIC,
                                      .probe=plic_probe,.validate=plic_validate};
static int plic_register(void) { return platform_driver_register(&plic_driver); }
DRIVER_INITCALL(plic_register);
PROBE_INITCALL(platform_probe_all);

/* DT ownership must be established before the allocator can reuse its input. */
int board_prepare(reg_t hart,reg_t dtb)
{
    if ((dtb&7) || dtb<0x80000000UL || dtb>PHYSTOP-DT_BLOB_LIMIT) return DEV_EINVAL;
    printk("DT entry hart=%d dtb=%p\n",(int)hart,(void *)dtb);
    int e=dt_load((void *)dtb,DT_BLOB_LIMIT); if (e) return e;
    const char *s; bool supported=false;
    for (unsigned i=0;!dt_string_at(dt_tree()->root,"compatible",i,&s);++i)
        supported |= !strcmp(s,"riscv-quard-star");
    return supported ? 0 : DEV_ENOTSUP;
}
int board_resources_prepare(reg_t hart)
{
    int e=initcall_run_drivers();
    if (!e) e=platform_prepare(hart);
    if (!e) e=platform_name_devices();
    if (e) { const DtNode *n=platform_error_node(); printk("DT resource error=%d node=%s\n",e,n?n->name:"<none>"); return e; }
    const PlatformPlic *p=platform_plic(); board_plic=(BoardPlic){p->base,p->size,p->sources,p->context};
    const char *path;
    if (dt_read_string(dt_find_path("/chosen"),"stdout-path",&path)) return DEV_ENODEV;
    console_node=dt_resolve_path(path);
    if (!dt_available(console_node)) return DEV_EINVAL;
    bool found_console=false;
    for (unsigned i=0;i<platform_device_count();++i) {
        PlatformDevice *dev=platform_device_at(i);
        if (!dev->driver) { printk("DT unmatched node=%s\n",dev->node->name); continue; }
        dev->required=dev->node==console_node || dev->driver->kind==PLATFORM_PLIC;
        found_console |= dev->node==console_node && dev->driver->type==DEVICE_CHAR;
        if (dev->name[0]) printk("DT bind %s node=%s mmio=%p irq=%d\n",dev->name,dev->node->name,(void *)dev->base,dev->irq);
    }
    printk("DT boot hart=%d bytes=%d arena=%d context=%d sources=%d\n",(int)hart,
           (int)dt_tree()->blob_bytes,(int)dt_tree()->arena_bytes,p->context,p->sources);
    return found_console ? 0 : DEV_ENODEV;
}
bool board_is_console(const DtNode *n) { return n==console_node; }
int board_device_ready(PlatformDevice *p)
{
    Device **target=p->node==console_node ? &console : 0;
    if (!target) return 0;
    if (*target) return DEV_EEXIST;
    return device_open(p->name,0,target);
}
int board_probe_device(PlatformDevice *p)
{
    Device *d=p->device; if (!d) return DEV_ENODEV;
    int e=device_register(d); if (!e) e=device_initialize(d);
    if (!e) e=board_device_ready(p);
    printk("DT probe %s driver=%s error=%d\n",p->name,p->driver->name,e);
    if (e) printk("device %s initialization failed: %d\n",p->name,e);
    return e;
}
void board_probe(void)
{
    int e=initcall_run_probes();
    if (e || !console) { printk("required device initialization error=%d\n",e); panic("required device initialization failed"); }
}
Device *board_console(void) { return console; } /* Borrowed: board owns an open. */
