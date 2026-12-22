// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Shared arena allocator.  Textures, command buffers and resource metadata
 * come from one mmap'd arena so that the freestanding build needs no libc
 * malloc and no heap growth policy.
 */

#include <stddef.h>
#include <stdint.h>

#include "ps2gl_drm/ps2_platform.h"

#define ARENA_BYTES	(8u * 1024u * 1024u)
#define ARENA_ALIGN	16u

struct arena_block {
	size_t size;		/* payload bytes, excluding this header */
	unsigned int free;
	struct arena_block *next;
};

static unsigned char *arena_base;
static size_t arena_size;
static struct arena_block *arena_head;

static size_t align_up(size_t value, size_t alignment)
{
	return (value + alignment - 1) & ~(alignment - 1);
}

static int arena_init(void)
{
	void *p;

	if (arena_base)
		return 0;

	p = ps2_os_mmap(0, ARENA_BYTES, PS2_PROT_READ | PS2_PROT_WRITE,
			PS2_MAP_PRIVATE | PS2_MAP_ANONYMOUS, -1, 0);
	if (!p)
		return -1;

	arena_base = p;
	arena_size = ARENA_BYTES;
	arena_head = (struct arena_block *)arena_base;
	arena_head->size = ARENA_BYTES - sizeof(*arena_head);
	arena_head->free = 1;
	arena_head->next = NULL;

	return 0;
}

void *ps2_mem_alloc(size_t bytes)
{
	struct arena_block *block;

	if (!arena_base && arena_init())
		return NULL;

	bytes = align_up(bytes, ARENA_ALIGN);

	for (block = arena_head; block; block = block->next) {
		if (!block->free || block->size < bytes)
			continue;

		if (block->size > bytes + sizeof(*block) + ARENA_ALIGN) {
			struct arena_block *split =
				(struct arena_block *)((unsigned char *)block +
						       sizeof(*block) + bytes);

			split->size = block->size - bytes - sizeof(*block);
			split->free = 1;
			split->next = block->next;
			block->next = split;
			block->size = bytes;
		}

		block->free = 0;
		return (unsigned char *)block + sizeof(*block);
	}

	return NULL;
}

void *ps2_mem_zalloc(size_t bytes)
{
	void *p = ps2_mem_alloc(bytes);

	if (p)
		ps2_memset(p, 0, bytes);
	return p;
}

void ps2_mem_free(void *ptr)
{
	struct arena_block *block;

	if (!ptr)
		return;

	block = (struct arena_block *)((unsigned char *)ptr - sizeof(*block));
	block->free = 1;

	/* Coalesce with the following block and then with the whole list. */
	for (block = arena_head; block; block = block->next) {
		if (!block->free)
			continue;
		while (block->next && block->next->free) {
			block->size += sizeof(*block) + block->next->size;
			block->next = block->next->next;
		}
	}
}

size_t ps2_mem_used(void)
{
	size_t used = 0;
	struct arena_block *block;

	for (block = arena_head; block; block = block->next)
		if (!block->free)
			used += block->size;
	return used;
}

size_t ps2_mem_available(void)
{
	size_t avail = 0;
	struct arena_block *block;

	for (block = arena_head; block; block = block->next)
		if (block->free)
			avail += block->size;
	return avail ? avail : (arena_size ? 0 : ARENA_BYTES);
}
