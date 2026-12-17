/* Host tests need the linkage macros without the target system headers. */
#ifndef TEST_KOS_CDEFS_H
#define TEST_KOS_CDEFS_H

#ifdef __cplusplus
#define __BEGIN_DECLS extern "C" {
#define __END_DECLS }
#else
#define __BEGIN_DECLS
#define __END_DECLS
#endif

#endif
