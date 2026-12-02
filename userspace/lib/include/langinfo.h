#ifndef _VESPLIB_LANGINFO_H
#define _VESPLIB_LANGINFO_H

#ifdef __cplusplus
extern "C" {
#endif

typedef int nl_item;

#define CODESET     0
#define D_T_FMT     1
#define D_FMT       2
#define T_FMT       3
#define T_FMT_AMPM  4
#define AM_STR      5
#define PM_STR      6
#define RADIXCHAR   7
#define THOUSEP     8
#define YESEXPR     9
#define NOEXPR      10
#define CRNCYSTR    11

char *nl_langinfo(nl_item item);

#ifdef __cplusplus
}
#endif

#endif /* _VESPLIB_LANGINFO_H */
