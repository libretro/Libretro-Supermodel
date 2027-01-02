/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * JitMemory.c
 *
 * See JitMemory.h.
 */

#include "JitMemory.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__SWITCH__)
#include "CPU/PowerPC/Jit/switch_jit.h"
#elif defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#include <sys/mman.h>
#define HAVE_MMAP_CODE
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif

#ifdef __SWITCH__
static unsigned parts_taken;                 /* a bit for each */

static unsigned parts_of(size_t size)
{
   return (1u << ((size + JIT_MEMORY_PART - 1) / JIT_MEMORY_PART)) - 1;
}
#endif

UINT8 *jit_memory_take(size_t size, ptrdiff_t *distance)
{
   *distance = 0;
   {
#if defined(_WIN32)
   return (UINT8 *)VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#elif defined(__SWITCH__)
   const unsigned parts = parts_of(size);
   unsigned at          = 0;

   while (at * JIT_MEMORY_PART + size <= JIT_MEMORY_MOST && (parts_taken & parts << at))
      at++;
   if (at * JIT_MEMORY_PART + size > JIT_MEMORY_MOST || !switch_jit_init(JIT_MEMORY_MOST))
      return NULL;
   parts_taken |= parts << at;
   *distance    = (UINT8 *)switch_jit_rx() - (UINT8 *)switch_jit_rw();
   return (UINT8 *)switch_jit_rw() + at * JIT_MEMORY_PART;
#elif defined(HAVE_MMAP_CODE)
   int flags = MAP_PRIVATE | MAP_ANONYMOUS;
   void *code;
#ifdef MAP_JIT
   flags |= MAP_JIT;
#endif
   code = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
   return code == MAP_FAILED ? NULL : (UINT8 *)code;
#else
   (void)size;
   return NULL;
#endif
   }
}

void jit_memory_give(UINT8 *code, size_t size)
{
#if defined(_WIN32)
   (void)size;
   VirtualFree(code, 0, MEM_RELEASE);
#elif defined(__SWITCH__)
   parts_taken &= ~(parts_of(size) << ((size_t)(code - (UINT8 *)switch_jit_rw()) / JIT_MEMORY_PART));
   if (!parts_taken)
      switch_jit_close();
#elif defined(HAVE_MMAP_CODE)
   munmap(code, size);
#else
   (void)code;
   (void)size;
#endif
}

void jit_memory_writable(bool writable)
{
#if defined(__APPLE__) && defined(__aarch64__)
   if (__builtin_available(macOS 11.0, *))
      pthread_jit_write_protect_np(!writable);
#else
   (void)writable;
#endif
}

void jit_memory_publish(UINT8 *start, UINT8 *end, ptrdiff_t distance)
{
#if defined(__SWITCH__)
   switch_jit_publish(start + distance, end + distance);
#elif defined(__aarch64__) || defined(__arm__)
   (void)distance;
   __builtin___clear_cache((char *)start, (char *)end);
#else
   (void)start;
   (void)end;
   (void)distance;
#endif
}
