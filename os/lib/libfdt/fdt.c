// SPDX-License-Identifier: (GPL-2.0-or-later OR BSD-2-Clause)
/*
 * libfdt - Flat Device Tree manipulation
 * Copyright (C) 2006 David Gibson, IBM Corporation.
 */
#include "libfdt_env.h"

#include <fdt.h>
#include <libfdt.h>

#include "libfdt_internal.h"

/*
 * Minimal sanity check for a read-only tree. fdt_ro_probe_() checks
 * that the given buffer contains what appears to be a flattened
 * device tree with sane information in its header.
 */
int32_t fdt_ro_probe_(const void *fdt)
{
	uint32_t totalsize = fdt_totalsize(fdt);

	if (fdt_magic(fdt) == FDT_MAGIC) {
		/* Complete tree */
		// 检查支持的 DTB 版本。
		if (fdt_version(fdt) < FDT_FIRST_SUPPORTED_VERSION ||
		    fdt_last_comp_version(fdt) > FDT_LAST_SUPPORTED_VERSION)
			return -FDT_ERR_BADVERSION;
	} else if (fdt_magic(fdt) == FDT_SW_MAGIC) {
		/* Unfinished sequential-write blob */
		if (fdt_size_dt_struct(fdt) == 0)
			return -FDT_ERR_BADSTATE;
	} else {
		return -FDT_ERR_BADMAGIC;
	}

	if (totalsize < INT32_MAX)
		return totalsize;
	else
		return -FDT_ERR_TRUNCATED;
}

static int check_off_(uint32_t hdrsize, uint32_t totalsize, uint32_t off)
{
	return (off >= hdrsize) && (off <= totalsize);
}

static int check_block_(uint32_t hdrsize, uint32_t totalsize,
			uint32_t base, uint32_t size)
{
	if (!check_off_(hdrsize, totalsize, base))
		return 0; /* block start out of bounds */
	if ((base + size) < base)
		return 0; /* overflow */
	if (!check_off_(hdrsize, totalsize, base + size))
		return 0; /* block end out of bounds */
	return 1;
}

size_t fdt_header_size_(uint32_t version)
{
	if (version <= 1)
		return FDT_V1_SIZE;
	else if (version <= 2)
		return FDT_V2_SIZE;
	else if (version <= 3)
		return FDT_V3_SIZE;
	else if (version <= 16)
		return FDT_V16_SIZE;
	else
		return FDT_V17_SIZE;
}

size_t fdt_header_size(const void *fdt)
{
	// 按 DTB 版本选择头部长度。
	return fdt_header_size_(fdt_version(fdt));
}

// 检查 FDT header 的合法性
int fdt_check_header(const void *fdt)
{
	size_t hdrsize;

	// 校验魔数
	if (fdt_magic(fdt) != FDT_MAGIC)
		return -FDT_ERR_BADMAGIC;

	// 校验版本
	if ((fdt_version(fdt) < FDT_FIRST_SUPPORTED_VERSION) ||
	    (fdt_last_comp_version(fdt) > FDT_LAST_SUPPORTED_VERSION) ||
	    (fdt_version(fdt) < fdt_last_comp_version(fdt)))
		return -FDT_ERR_BADVERSION;

	// 校验大小
	hdrsize = fdt_header_size(fdt);
	if ((fdt_totalsize(fdt) < hdrsize) || (fdt_totalsize(fdt) > INT_MAX))
		return -FDT_ERR_TRUNCATED;

	// 检查内存保留表的范围。
	if (!check_off_(hdrsize, fdt_totalsize(fdt), fdt_off_mem_rsvmap(fdt)))
		return -FDT_ERR_TRUNCATED;

	// 校验结构块和字符串块
	if (fdt_version(fdt) < 17) {
		if (!check_off_(hdrsize, fdt_totalsize(fdt), fdt_off_dt_struct(fdt)))
			return -FDT_ERR_TRUNCATED;
	} else {
		if (!check_block_(hdrsize, fdt_totalsize(fdt),
				  fdt_off_dt_struct(fdt), fdt_size_dt_struct(fdt)))
			return -FDT_ERR_TRUNCATED;
	}

	if (!check_block_(hdrsize, fdt_totalsize(fdt),
			  fdt_off_dt_strings(fdt), fdt_size_dt_strings(fdt)))
		return -FDT_ERR_TRUNCATED;

	return 0;
}


// 依据给定 FDT 结构块中的 offset，找到下一个节点，并维护当前节点的深度
int fdt_next_node(const void *fdt, int offset, int *depth)
{
	int nextoffset = 0;	
	uint32_t tag;

	// 检查当前 offset 是否指向 FDT_BEGIN_NODE 并 获取下一个 token 的 offset
	if (offset >= 0)
		if ((nextoffset = fdt_check_node_token_and_next(fdt, offset)) < 0)
			return nextoffset;

	do {
		// 依据下一个 token 的 offset 获取 token
		offset = nextoffset;
		tag    = fdt_next_token(fdt, offset, &nextoffset);

		switch (tag) {
		case FDT_PROP:
		case FDT_NOP:
			break;
		
		// 下一个 token 是新节点的开始，depth++
		case FDT_BEGIN_NODE:
			if (depth)
				(*depth)++;
			break;
		
		// 下一个 token 是一个节点的结束，depth--
		case FDT_END_NODE:
			if (depth && ((--(*depth)) < 0))
				return nextoffset;
			break;
		
		// 下一个 token 是设备树结束
		case FDT_END:
			if ((nextoffset >= 0) || ((nextoffset == -FDT_ERR_TRUNCATED) && !depth))
				return -FDT_ERR_NOTFOUND;
			else
				return nextoffset;
		}
	} while (tag != FDT_BEGIN_NODE); // 一直找到 FDT_BEGIN_NODE 的 token

	return offset;
}


// 依据当前 offset 的 token，找到下一个 token，并把 offset 推进到下一个 token
uint32_t fdt_next_token(const void *fdt, int cur_offset, int *next_offset)
{
	const fdt32_t *tagp, *lenp;
	uint32_t tag, len;
	int offset = cur_offset;
	const char *p;

	*next_offset = -FDT_ERR_TRUNCATED;
	// 检查偏移合法性、对齐
	if (cur_offset < 0 || cur_offset % FDT_TAGSIZE) {
		*next_offset = -FDT_ERR_BADOFFSET;
		return FDT_END;
	}

	// 依据 offset 获取当前 token
	tagp = fdt_offset_ptr(fdt, offset, FDT_TAGSIZE);
	if (!tagp)
		return FDT_END;
	tag = fdt32_to_cpu(*tagp);	// // 转换到小端序

	// 移动 offset 到新位置
	offset += FDT_TAGSIZE;
	*next_offset = -FDT_ERR_BADSTRUCTURE;

	// 依据当前 token 的类型来选择应该如何移动 offset
	switch (tag) {
	// 是节点开始 token，next_offset 需要跳过 字符串 
	case FDT_BEGIN_NODE:
		// FDT_BEGIN_NODE 之后跟随的是以`/0`结尾的字符串，循环读取跳过这个字符串
		do {
			p = fdt_offset_ptr(fdt, offset, 1);
			offset++;
		} while (p && (*p != '\0'));

		// 未找到终止符，发生越界(p == NULL)
		if (!p)
			return FDT_END; 
		break;

	// 是节点属性 token：next_offset 需要跳过 len、nameoff、data 
	case FDT_PROP:
		lenp = fdt_offset_ptr(fdt, offset, sizeof(fdt32_t));
		// 检查长度字段是否完整。
		if (!lenp)
			return FDT_END;
		len = fdt32_to_cpu(*lenp);
		
		// 跳过 len、nameoff、data 
		offset += sizeof(struct fdt_property) - FDT_TAGSIZE + len;

		// v16 之前的属性值可能需要额外对齐。
		if (fdt_version(fdt) < 0x10 && len >= 8 && ((offset - len) % 8) != 0) {
			if (offset > INT_MAX - 4)
				return FDT_END;
			offset += 4;
		}
		break;
	
	// 整棵设备树结束 token，不用跳过了，前面 offset 已经 + 1 了 
	case FDT_END:
	// 节点结束 token
	case FDT_END_NODE:
	// 空操作 token
	case FDT_NOP:
		break;

	default:
		return FDT_END;
	}

	offset = FDT_TAGALIGN(offset);
	*next_offset = offset;
	return tag;
}

// 检查 offset 是否指向一个 node 的 token
// 成功时返回下一个 token 的 offset
int fdt_check_node_token_and_next(const void *fdt, int offset)
{
	if ((offset < 0) || (offset % FDT_TAGSIZE)||
	  	(fdt_next_token(fdt, offset, &offset) != FDT_BEGIN_NODE))
		return -FDT_ERR_BADOFFSET;

	return offset;
}

// 检查 offset 是否指向一个 property 的 token
// 成功时返回下一个 token 的 offset
int fdt_check_prop_token_and_next(const void *fdt, int offset)
{
	if ((offset < 0) || (offset % FDT_TAGSIZE) ||
	 	(fdt_next_token(fdt, offset, &offset) != FDT_PROP))
		return -FDT_ERR_BADOFFSET;

	return offset;
}

// 依据在结构块中的偏移，得到在 DTB 中的地址
const void *fdt_offset_ptr(const void *fdt, int offset, unsigned int len)
{
	// // 转换得到在 DTB 中的字节偏移
	unsigned int absoffset = offset + fdt_off_dt_struct(fdt);

	if (offset < 0 || (absoffset + len) > fdt_totalsize(fdt))
		return NULL;

	return (const char *)fdt + absoffset;
}

int fdt_first_subnode(const void *fdt, int offset)
{
	int depth = 0;

	offset = fdt_next_node(fdt, offset, &depth);
	if (offset < 0 || depth != 1)
		return -FDT_ERR_NOTFOUND;

	return offset;
}

int fdt_next_subnode(const void *fdt, int offset)
{
	int depth = 1;

	/*
	 * With respect to the parent, the depth of the next subnode will be
	 * the same as the last.
	 */
	do {
		offset = fdt_next_node(fdt, offset, &depth);
		if (offset < 0 || depth < 1)
			return -FDT_ERR_NOTFOUND;
	} while (depth > 1);

	return offset;
}

const char *fdt_find_string_(const char *strtab, int tabsize, const char *s)
{
	int len = strlen(s) + 1;
	const char *last = strtab + tabsize - len;
	const char *p;

	for (p = strtab; p <= last; p++)
		if (memcmp(p, s, len) == 0)
			return p;
	return NULL;
}

int fdt_move(const void *fdt, void *buf, int bufsize)
{
	// 检查目标缓冲区大小。
	if (bufsize < 0)
		return -FDT_ERR_NOSPACE;

	FDT_RO_PROBE(fdt);

	if (fdt_totalsize(fdt) > (unsigned int)bufsize)
		return -FDT_ERR_NOSPACE;

	memmove(buf, fdt, fdt_totalsize(fdt));
	return 0;
}
