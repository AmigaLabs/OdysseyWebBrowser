#include "config.h"
#include <exec/types.h>
#include <stdlib.h>
#include <proto/exec.h>
#include "Platform.h"

namespace WTF {
class HasAltivec {
	private:	
		bool m_hasAltivec;

	public:	

	HasAltivec()
	{
		LONG altivec = 0;
		GetCPUInfoTags(GCIT_VectorUnit, &altivec, TAG_DONE);
		m_hasAltivec = altivec == 1;
	}

	bool hasAltivec()
	{
		static HasAltivec __hs;
		return m_hasAltivec;
	}
};
}

/* The JIT's code is written as data: the data cache is written back and the
 * instruction cache dropped over it before it runs. */
extern "C" void wtfCacheFlush(void *code, size_t size)
{
	CacheClearE(code, size, CACRF_ClearI | CACRF_ClearD);
}

/* Page-aligned memory for the JavaScript heap and the JIT, executable when
 * the JIT writes code into it. */
extern "C" void* wtfAllocAligned(size_t size, size_t alignment, int executable)
{
	return AllocVecTags(size, AVT_Type, executable ? MEMF_EXECUTABLE : MEMF_PRIVATE,
		AVT_Alignment, alignment, AVT_ClearWithValue, 0, TAG_DONE);
}

extern "C" void wtfFreeAligned(void* p)
{
	FreeVec(p);
}
