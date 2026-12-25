/* Independent two-pass unflattening, inspired by the bookos device-tree
 * notes. Parsing primitives are from the vendored, read-only libfdt. */
#include <dts/dt.h>
#include <libfdt.h>

void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
int strcmp(const char *, const char *);

static u8 owned_blob[DT_BLOB_LIMIT] __attribute__((aligned(8)));
static u8 arena[DT_ARENA_LIMIT + 8] __attribute__((aligned(8)));
static DtTree tree;
static size_t cursor;

static u32 read_big_endian(const void *p);
static void *reserve(size_t bytes, bool dry);
static int unflatten(bool dry);

/* 加载并保存 DTB，然后展开为可查询的节点树。 */
int dt_load(const void *blob, size_t bytes)
{
    memset(&tree, 0, sizeof(tree));
    if (!blob || bytes < sizeof(struct fdt_header))
        return DEV_EINVAL;

    // 从 fdt_header 中获取设备树的总字节数，进行检查
    u32 total = read_big_endian((const u8 *)blob + 4);
    if (total > DT_BLOB_LIMIT)
        return DEV_ENOSPC;
    if (total < sizeof(struct fdt_header) || total > bytes)
        return DEV_EINVAL;

    // 拷贝到 owned_blob
    memcpy(owned_blob, blob, total);
    // 检查设备树的完整性
    if (fdt_check_full(owned_blob, total))
        return DEV_EINVAL;

    // 进行两次展开，第一次计算所需空间，第二次实际展开
    int error = unflatten(true);
    if (error)
        return error;
    size_t needed = cursor;
    const u64 sentinel = 0xdeadbeefdeadbeefULL;
    memcpy(arena + needed, &sentinel, sizeof(sentinel));
    error = unflatten(false);

    u64 actual;
    memcpy(&actual, arena + needed, sizeof(actual));
    if (error || cursor != needed || actual != sentinel)
        goto fail;
    tree.blob_bytes  = total;
    tree.arena_bytes = needed;

    // 解析 phandle
    for (DtNode *n = tree.nodes; n; n = n->next) {
        const DtProperty *p = dt_property(n, "phandle");
        if (p) {
            if (p->length != 4)
                goto invalid;
            n->phandle = read_big_endian(p->value);
            if (!n->phandle || n->phandle == 0xffffffffU)
                goto invalid;
            for (DtNode *old = tree.nodes; old != n; old = old->next)
                if (old->phandle == n->phandle) goto invalid;
        }
    }
    return 0;
invalid: error = DEV_EINVAL;
fail:
    memset(&tree, 0, sizeof(tree));
    return error ? error : DEV_EIO;
}

// 把 DTB 中按顺序排列的节点和属性，组织成内存中方便查询的树
static int unflatten(bool dry)
{
    DtNode *parents[DT_DEPTH_LIMIT];    // 当前深度分支 depth 的父节点
    DtNode *last_child[DT_DEPTH_LIMIT]; // 当前深度分支 depth 的最后一个 child 节点

    DtNode **all = &tree.nodes;
    cursor = 0;
    int offset = -1, depth = -1;

    // 遍历 node，按照深度优先遍历，传入当前 offset，返回的 offset 是下一个 node token 位置 
    while ((offset = fdt_next_node(owned_blob, offset, &depth)) >= 0) {
        if (depth < 0)  // 深度信息回到 -1，遍历完毕所有节点
            break;
        
        // 限制树的大小
        if ((unsigned)depth >= DT_DEPTH_LIMIT)
            return DEV_ENOSPC;

        // 第一次 dry == true，只计算空间
        DtNode *node = reserve(sizeof(*node), dry);
        if (!node)
            return DEV_ENOSPC;

        // 把 node 组织为树
        if (!dry) {
            node->name = fdt_get_name(owned_blob, offset, 0);
            if (!node->name)
                return DEV_EINVAL;

            // depth >= 1 才有父节点
            if (depth) {
                // 记录当前 node 的父节点
                node->parent = parents[depth - 1];

                // 世子之争
                // 有兄弟节点，记录当前 node 的兄弟节点
                if (last_child[depth - 1])
                    last_child[depth - 1]->sibling = node;
                else 
                // 父节点没有 child 节点，当前 node 作为 父节点的 child 节点
                    node->parent->child = node;

                // 当前 node 作为 父节点的 last_child 节点
                last_child[depth - 1] = node;
            }
            // 0 depth为根节点
            else if(depth == 0)
                tree.root = node;

            // 因为是深度优先遍历，当前 node 作为当前深度分支当前 depth 的父节点
            parents[depth]    = node;
            last_child[depth] = 0;

            *all = node;        
             all = &node->next;
            ++tree.node_count;
        }

        // 把当前 node 的 property 组织成链表
        DtProperty **last = dry ? 0 : &node->properties;
        int prop;
        fdt_for_each_property_offset(prop, owned_blob, offset) {
            DtProperty *property = reserve(sizeof(*property), dry);
            // 分配当前 property 的内存
            if (!property)
                return DEV_ENOSPC;
            // 填写内存
            if (!dry) {
                // 依据 offset 获取 property 的 name、value、len
                int len;
                property->value  = fdt_getprop_by_offset(owned_blob, prop, &property->name, &len);
                property->length = len;

                // 遍历当前 node 的 property 链表，禁止同名
                for (DtProperty *q = node->properties; q; q = q->next){
                    if (!strcmp(q->name, property->name))
                        return DEV_EEXIST;
                }
                // 把 property 插入当前链表
                *last = property;
                 last = &property->next;

                ++tree.property_count;
            }
        }
        if (prop != -FDT_ERR_NOTFOUND)
            return DEV_EINVAL;
    }

    return offset < 0 && offset != -FDT_ERR_NOTFOUND ? DEV_EINVAL : 0;
}

static void *reserve(size_t bytes, bool dry)
{
    cursor = (cursor + 7) & ~7UL;
    if (cursor > DT_ARENA_LIMIT || bytes > DT_ARENA_LIMIT - cursor)
        return 0;
    void *p = arena + cursor;
    cursor += bytes;
    if (!dry) memset(p, 0, bytes);
    return p;
}

const DtTree *dt_tree(void)
{
    return &tree;
}

// 查询 节点 的 property
const DtProperty *dt_property(const DtNode *n, const char *name)
{
    if (!n || !name)
        return 0;

    for (DtProperty *p = n->properties; p; p = p->next)
        if (!strcmp(p->name, name))
            return p;

    return 0;
}

// 按大端序读取 32 位整数
static u32 read_big_endian(const void *p)
{
    const u8 *b = p;
    return ((u32)b[0] << 24) | ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3];
}


// 读取 u32 属性值
int dt_read_u32(const DtNode *n, const char *name, u32 *out)
{
    const DtProperty *p = dt_property(n, name);
    if (p && p->length != 4)
        return DEV_EINVAL;
    return dt_read_u32_array(n, name, 0, out);
}

// 读取 u32 数组指定索引的属性值
int dt_read_u32_array(const DtNode *n, const char *name, unsigned index, u32 *out)
{
    const DtProperty *p = dt_property(n, name);
    if (!out) return DEV_EINVAL;
    if (!p) return DEV_ENODEV;
    if (p->length % 4 || index >= p->length / 4) return DEV_EINVAL;
    *out = read_big_endian((const u8 *)p->value + index * 4);
    return 0;
}

// 读取字符串属性值
int dt_read_string(const DtNode *n, const char *name, const char **out)
{
    return dt_string_at(n, name, 0, out);
}


// 读取字符串数组指定索引的属性值
int dt_string_at(const DtNode *n, const char *name, unsigned index, const char **out)
{
    // 依据 node 获取 指定的 property
    const DtProperty *p = dt_property(n, name);
    if (!out) return DEV_EINVAL;
    if (!p)   return DEV_ENODEV;

    // 属性长度不能为 0 且 属性最后一个字节必须为 \0
    if (!p->length || ((const char *)p->value)[p->length - 1])
        return DEV_EINVAL;

    unsigned pos = 0;   // 当前正在解析的字节位置
    unsigned i   = 0;   // 当前正在解析的字符串下标

    /* 逐字节遍历当前 property */
    while (pos < p->length) {
        const char *s = (const char *)p->value + pos;
        // 获取当前字符串的字节数（遍历到 `/0`）
        unsigned len  = 0;
        while (pos + len < p->length && s[len])
            ++len;

        // 如果当前字符串下标等于目标下标，则返回该字符串的指针
        if (i++ == index) {
            *out = s;
            return 0;
        }
        // 不是则继续遍历
        pos += len + 1;
    }
    return DEV_ENODEV;
}


bool dt_read_bool(const DtNode *n, const char *name)
{
    return dt_property(n, name) != 0;
}


DtNode *dt_find_path(const char *path)
{
    if (!path || *path != '/') return 0;
    DtNode *n = tree.root;
    ++path;
    while (*path && n) {
        const char *end = path;
        while (*end && *end != '/') ++end;
        DtNode *child = n->child;
        for (; child; child = child->sibling) {
            const char *s = child->name, *p = path;
            while (p < end && *s && *p == *s) {
                ++p;
                ++s;
            }
            if (p == end && !*s) break;
        }
        n = child;
        path = *end ? end + 1 : end;
    }
    return n;
}


DtNode *dt_find_phandle(u32 id)
{
    if (!id || id == 0xffffffffU) return 0;
    for (DtNode *n = tree.nodes; n; n = n->next) if (n->phandle == id) return n;
    return 0;
}


DtNode *dt_resolve_path(const char *path)
{
    char key[256];
    if (!path) return 0;
    unsigned i = 0;
    while (path[i] && path[i] != ':') {
        if (i == sizeof(key) - 1) return 0;
        key[i] = path[i];
        ++i;
    }
    key[i] = 0;
    if (*key == '/') return dt_find_path(key);
    const char *absolute;
    if (dt_read_string(dt_find_path("/aliases"), key, &absolute) || *absolute != '/') return 0;
    return dt_find_path(absolute);
}


bool dt_available(const DtNode *n)
{
    if (!n) return false;
    for (; n; n = n->parent) {
        const char *s;
        int err = dt_read_string(n, "status", &s);
        if (err == DEV_ENODEV) continue;
        if (err || (strcmp(s, "okay") && strcmp(s, "ok"))) return false;
    }
    return true;
}


int dt_get_reg_at(const DtNode *n, unsigned index, u64 *addr, u64 *size)
{
    if (!n || !n->parent || !addr || !size) return DEV_EINVAL;
    u32 ac = 2, sc = 1;
    int err = dt_read_u32(n->parent, "#address-cells", &ac);
    if (err && err != DEV_ENODEV) return err;
    err = dt_read_u32(n->parent, "#size-cells", &sc);
    if (err && err != DEV_ENODEV) return err;
    if (ac < 1 || ac > 2 || sc < 1 || sc > 2) return DEV_ENOTSUP;
    const DtProperty *p = dt_property(n, "reg");
    if (!p || !p->length || p->length % ((ac + sc) * 4)) return DEV_EINVAL;
    if (index >= p->length / ((ac + sc) * 4)) return DEV_ENODEV;
    const u8 *value = (const u8 *)p->value + index * (ac + sc) * 4;
    *addr = 0;
    *size = 0;
    for (unsigned i = 0; i < ac; ++i) *addr = (*addr << 32) | read_big_endian(value + i * 4);
    for (unsigned i = 0; i < sc; ++i) *size = (*size << 32) | read_big_endian(value + (ac + i) * 4);
    for (const DtNode *bus = n->parent; bus && bus->parent; bus = bus->parent) {
        p = dt_property(bus, "ranges");
        if (!p || p->length) return DEV_ENOTSUP;
    }
    if (!*size || *addr + *size < *addr) return DEV_EINVAL;
    return 0;
}


int dt_get_irq(const DtNode *n, DtNode **parent, unsigned *irq)
{
    if (!n || !parent || !irq) return DEV_EINVAL;
    if (dt_property(n, "interrupts-extended")) return DEV_ENOTSUP;
    u32 id;
    const DtNode *p = n;
    while (p && !dt_property(p, "interrupt-parent")) p = p->parent;
    if (!p || dt_read_u32(p, "interrupt-parent", &id)) return DEV_EINVAL;
    *parent = dt_find_phandle(id);
    u32 cells;
    if (!*parent || !dt_available(*parent) || !dt_read_bool(*parent, "interrupt-controller") ||
        dt_read_u32(*parent, "#interrupt-cells", &cells) || cells != 1) return DEV_EINVAL;
    return dt_read_u32(n, "interrupts", irq);
}

int dt_get_reg(const DtNode *n, u64 *addr, u64 *size) { return dt_get_reg_at(n,0,addr,size); }
