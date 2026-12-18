/* ARiAOS4 build of Odyssey: WebKit has a WTF::Lock, and the system's
 * dos/dosextens.h has a struct Lock that Odyssey never uses. With ODYSSEY
 * defined the system one is renamed while the header is read; a Lock()
 * macro defined before (the dos inline calls) is kept. */
#ifdef ODYSSEY
#pragma push_macro("Lock")
#undef Lock
#define Lock ariaos4_dos_Lock
#include_next <dos/dosextens.h>
#undef Lock
#pragma pop_macro("Lock")
#else
#include_next <dos/dosextens.h>
#endif
