// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include "ipackageTestPck.h"


// ACF includes
#include <icomp/export.h>


namespace ipackageTestPck
{


I_EXPORT_PACKAGE(
			"Acf/ipackageTestPck",
			"Package for the test of the package loader, it is not a part of ACF",
			IM_PROJECT("ACF") IM_COMPANY("ImagingTools"));


extern "C" I_FUNCTION_EXPORT icomp::CCompositeLock* CreateLock()
{
	return new icomp::CCompositeLock;
}


extern "C" I_FUNCTION_EXPORT void DestroyLock(icomp::CCompositeLock* lockPtr)
{
	delete lockPtr;
}


extern "C" I_FUNCTION_EXPORT bool RunInLock(
			icomp::CCompositeLock* lockPtr,
			const char* wantedId,
			int timeoutMs,
			void (*functionPtr)(void* dataPtr),
			void* dataPtr)
{
	if (!lockPtr->TryLockFor(timeoutMs, wantedId)){
		return false;
	}

	functionPtr(dataPtr);

	lockPtr->Unlock();

	return true;
}


} // namespace ipackageTestPck


