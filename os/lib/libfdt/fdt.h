/* SPDX-License-Identifier: (GPL-2.0-or-later OR BSD-2-Clause) */
#ifndef FDT_H
#define FDT_H
/*
 * libfdt —— 扁平设备树操作库
 * Copyright (C) 2006 David Gibson, IBM Corporation.
 * Copyright 2012 Kim Phillips, Freescale Semiconductor.
 */

#ifndef __ASSEMBLY__

struct fdt_header {
	fdt32_t magic;			     /* 设备树魔数，值为 FDT_MAGIC */
	fdt32_t totalsize;		 	 /* 整个设备树二进制数据的总字节数 */
	fdt32_t off_dt_struct;		 /* 结构块相对于设备树起始地址的字节偏移 */
	fdt32_t off_dt_strings;		 /* 字符串块相对于设备树起始地址的字节偏移 */
	fdt32_t off_mem_rsvmap;		 /* 内存保留表相对于设备树起始地址的字节偏移 */
	fdt32_t version;		 	 /* 设备树二进制格式版本 */
	fdt32_t last_comp_version;	 /* 向后兼容的最低格式版本 */

	/* 以下字段从格式版本 2 开始提供 */
	fdt32_t boot_cpuid_phys;	 /* 启动处理器的物理编号 */
	/* 以下字段从格式版本 3 开始提供 */
	fdt32_t size_dt_strings;	 /* 字符串块的字节数 */

	/* 以下字段从格式版本 17 开始提供 */
	fdt32_t size_dt_struct;		 /* 结构块的字节数 */
};

struct fdt_reserve_entry {
	fdt64_t address;
	fdt64_t size;
};

struct fdt_node_header {
	fdt32_t tag;
	char name[0];
};

struct fdt_property {
	fdt32_t tag;
	fdt32_t len;
	fdt32_t nameoff;
	char data[0];
};

#endif /* 非汇编代码部分结束 */

#define FDT_MAGIC	0xd00dfeed	/* 用于识别设备树二进制格式的魔数 */
#define FDT_TAGSIZE	sizeof(fdt32_t)

#define FDT_BEGIN_NODE	0x1		/* 节点开始标记，后接以空字符结尾的节点名称 */
#define FDT_END_NODE	0x2		/* 节点结束标记 */
#define FDT_PROP	0x3		/* 属性标记，后接长度、名称在字符串块中的偏移和属性值 */
#define FDT_NOP		0x4		/* 空操作标记 */
#define FDT_END		0x9

#define FDT_V1_SIZE	(7*sizeof(fdt32_t))
#define FDT_V2_SIZE	(FDT_V1_SIZE + sizeof(fdt32_t))
#define FDT_V3_SIZE	(FDT_V2_SIZE + sizeof(fdt32_t))
#define FDT_V16_SIZE	FDT_V3_SIZE
#define FDT_V17_SIZE	(FDT_V16_SIZE + sizeof(fdt32_t))

#endif /* FDT_H 头文件保护结束 */
