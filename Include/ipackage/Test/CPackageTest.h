// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QLibrary>
#include <QtCore/QObject>
#include <QtTest/QtTest>

// ACF includes
#include <icomp/CCompositeLock.h>
#include <itest/CStandardTestExecutor.h>


class CPackageTest : public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void initTestCase();
	void cleanupTestCase();

	// Component accessor tests
	void testComponentAccessorCreation();
	void testComponentAccessorWithoutPackages();

	// Registries manager tests
	void testRegistriesManagerCreation();
	void testRegistriesManagerLoadEmptyConfig();

	// Tests of the registry of the composite locks, which the loaded packages share. The order is important: a package is
	// never unloaded, so it keeps the registry for the next tests
	void testLockRegistry_PackageStartsWithItsOwnRegistry();
	void testLockRegistry_ThreadIsWokenByTheOtherModule();
	void testLockRegistry_IncompatibleRegistryIsRejected();
	void testLockRegistry_LoadedPackageUsesTheCommonRegistry();
	void testLockRegistry_LockKeepsItsRegistry();
	void testLockRegistry_SecondRegistryIsRejected();

private:
	/**
		The circle of a lock of the test program and a lock of the test package. Each thread runs the code of its module.
		\param	timeoutMs	how long the threads wait in the circle.
		\return	number of the hand-overs, or -1 if the test package cannot be used.
	*/
	int RunCircle(icomp::CCompositeLock& packageLock, int timeoutMs, int& enteredCount);

	/**
		A thread waits in the code of the test program for the lock that the code of the test package releases.
		\return	number of the rounds in which the waiting thread got the lock, or -1 if the test package cannot be used.
	*/
	int RunWakeUps(icomp::CCompositeLock& lock);

	QLibrary m_testPackage;

	/**
		Constructed in the test package before the package is loaded by \c CPackagesLoaderComp.
	*/
	icomp::CCompositeLock* m_earlyLockPtr = nullptr;
};
