/* PC stand-in for FatFs's ff.h: the types and constants RA/ra.h and RA/ra.c use */
#ifndef PC_FF_H
#define PC_FF_H
#include <stdio.h>
typedef unsigned int  UINT;
typedef unsigned char BYTE;
typedef char          TCHAR;
typedef unsigned long FSIZE_t;
typedef struct { FILE *f; } FIL;
typedef enum { FR_OK = 0, FR_NO_FILE = 4 } FRESULT;
#define FA_READ        0x01
#define FA_WRITE       0x02
#define FA_OPEN_APPEND 0x30
#endif
