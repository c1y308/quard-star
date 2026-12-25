#ifndef TIMEROS_DT_H
#define TIMEROS_DT_H

#include <timeros/device.h>

#define DT_BLOB_LIMIT (64U * 1024)
#define DT_ARENA_LIMIT (128U * 1024)
#define DT_DEPTH_LIMIT 32U

/* Values/names refer to the owned blob; all storage has boot lifetime. */
typedef struct dt_property {
    const char *name;

    /*采用 void *指针 + len 存储数据 */
    const void *value;
    unsigned    length;

    struct dt_property *next;   // 链表形式串联同一个 node 的 property
} DtProperty;

typedef struct dt_node {
    const char *name;
    u32         phandle;    // 设备唯一数字标识符
    struct dt_node *parent, *child, *sibling, *next;    // child 只指向第一个
    DtProperty *properties;
} DtNode;

typedef struct {
    DtNode *root, *nodes;
    size_t blob_bytes, arena_bytes;
    unsigned node_count, property_count;
} DtTree;


/* Input is a bounded readable buffer. Copies before validation/unflattening. */
int dt_load(const void *blob, size_t bytes);    // 加载设备树
const DtTree *dt_tree(void);                    // 查询设备树
const DtProperty *dt_property(const DtNode *, const char *);    // 查询 节点 的 property

/* 读取节点属性。 */
int dt_read_u32(const DtNode *, const char *, u32 *);
int dt_read_u32_array(const DtNode *, const char *, unsigned, u32 *);
int dt_read_string(const DtNode *, const char *, const char **);
int dt_string_at(const DtNode *, const char *, unsigned, const char **);
bool dt_read_bool(const DtNode *, const char *);

/* 查找节点并解析设备资源。 */
DtNode *dt_find_path(const char *);
DtNode *dt_find_phandle(u32);
DtNode *dt_resolve_path(const char *); /* absolute path or /aliases name, optional :options */
bool dt_available(const DtNode *);
int dt_get_reg_at(const DtNode *, unsigned, u64 *, u64 *);
int dt_get_reg(const DtNode *, u64 *, u64 *);
int dt_get_irq(const DtNode *, DtNode **, unsigned *);

#endif
