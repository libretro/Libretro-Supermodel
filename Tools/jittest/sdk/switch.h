/* As much of libnx and libounce as the code cache (Jit/switch_jit.c) asks for;
 * jittest.c has the functions */
#ifndef JITTEST_SWITCH_H
#define JITTEST_SWITCH_H

#include <stddef.h>
#include <stdint.h>

typedef uint64_t u64;
typedef uint32_t Result;
typedef uint32_t Handle;
typedef enum { JitType_SetProcessMemoryPermission, JitType_CodeMemory } JitType;
typedef struct
{
   JitType type;
   size_t size;
   void *src_addr, *rx_addr, *rw_addr;
} Jit;

#define R_FAILED(rc)    ((rc) != 0)
#define R_SUCCEEDED(rc) ((rc) == 0)
#define jitGetRwAddr(j) ((j)->rw_addr)
#define jitGetRxAddr(j) ((j)->rx_addr)

Result jitCreate(Jit *jit, size_t size);
Result jitClose(Jit *jit);
Result kaihenPublishJitAlias(Jit *jit, size_t offset, const void *bytes, size_t size);
void armDCacheFlush(void *at, size_t size);
void armICacheInvalidate(void *at, size_t size);

#endif
