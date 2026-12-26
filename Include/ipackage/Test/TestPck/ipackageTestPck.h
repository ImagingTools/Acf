// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// ACF includes
#include <icomp/CCompositeLock.h>


/**
	Functions exported by the package 'ipackageTestPck'. They run the lock code that is linked into the package,
	as the composites do that are created in a package.
*/
namespace ipackageTestPck
{


#define I_TEST_PACKAGE_FILE_NAME "ipackageTestPck.testarp"


typedef icomp::CCompositeLock* (*CreateLockFunc)();
typedef void (*DestroyLockFunc)(icomp::CCompositeLock* lockPtr);

/**
	Calls the function while the thread owns the lock.
	\return	false, if the thread did not get the lock in time.
*/
typedef bool (*RunInLockFunc)(
			icomp::CCompositeLock* lockPtr,
			const char* wantedId,
			int timeoutMs,
			void (*functionPtr)(void* dataPtr),
			void* dataPtr);


} // namespace ipackageTestPck


