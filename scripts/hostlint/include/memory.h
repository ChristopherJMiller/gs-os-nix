/* memory.h for host parsing only: the Memory Manager calls the VM makes
 * (memory.c), as ORCA/C's ORCACDefs memory.h and types.h declare them -- there
 * they are `pascal ... inline(0x0902,dispatcher)` tool calls, and _toolErr is
 * the error the glue leaves. */
#ifndef SHIM_MEMORY_H
#define SHIM_MEMORY_H
typedef unsigned short Word;
typedef unsigned long LongWord;
typedef char *Pointer;
typedef Pointer *Handle;
extern int _toolErr;
#define attrBank    0x0001
#define attrPage    0x0004
#define attrNoSpec  0x0008
#define attrNoCross 0x0010
#define attrFixed   0x4000
#define attrLocked  0x8000
Word MMStartUp(void);
Handle NewHandle(LongWord, Word, Word, Pointer);
void DisposeHandle(Handle);
#endif
