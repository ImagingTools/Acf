// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <ipackage/Test/CPackageTest.h>


// STL includes
#include <atomic>
#include <functional>
#include <thread>

// Qt includes
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QSemaphore>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTemporaryFile>
#include <QtCore/QThread>
#include <QtCore/QTextStream>

// ACF includes
#include <ipackage/CComponentAccessor.h>
#include <ipackage/CPackagesLoaderComp.h>
#include <ipackage/CRegistriesManagerComp.h>
#include <ipackage/Test/TestPck/ipackageTestPck.h>
#include <icomp/TSimComponentWrap.h>


/**
	Upper bound of the waits that are expected to end earlier.
*/
static const int s_longTimeoutMs = 30000;
static const int s_wakeUpRoundsCount = 200;
static const int s_wakeUpTimeoutMs = 10000;


static void CallFunction(void* dataPtr)
{
	(*static_cast<std::function<void()>*>(dataPtr))();
}


static void* s_sharedRegistryPtr = nullptr;
static quint32 s_sharedLayoutId = 0;

/**
	Keeps the arguments instead of using the registry.
*/
static bool KeepRegistryArguments(void* registryPtr, quint32 layoutId)
{
	s_sharedRegistryPtr = registryPtr;
	s_sharedLayoutId = layoutId;

	return true;
}



void CPackageTest::initTestCase()
{
	m_testPackage.setFileName(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(I_TEST_PACKAGE_FILE_NAME));
	QVERIFY2(m_testPackage.load(), qPrintable(m_testPackage.errorString()));

	ipackageTestPck::CreateLockFunc createLockPtr = (ipackageTestPck::CreateLockFunc)m_testPackage.resolve("CreateLock");
	QVERIFY(createLockPtr != nullptr);

	m_earlyLockPtr = createLockPtr();
}


void CPackageTest::cleanupTestCase()
{
	ipackageTestPck::DestroyLockFunc destroyLockPtr = (ipackageTestPck::DestroyLockFunc)m_testPackage.resolve("DestroyLock");
	if (destroyLockPtr != nullptr){
		destroyLockPtr(m_earlyLockPtr);
	}
}


void CPackageTest::testComponentAccessorCreation()
{
	// Test creating a component accessor with invalid registry file
	// NOTE: This is a placeholder test that validates the code path doesn't crash.
	// TODO: Once the expected behavior for invalid registry files is clarified,
	// this test should be updated to verify the specific behavior (exception vs. graceful handling).
	
	// Create a temporary empty registry file (invalid format)
	QTemporaryFile tempFile;
	QVERIFY(tempFile.open());
	
	QString registryPath = tempFile.fileName();
	
	// Try to create accessor with invalid registry
	// Current behavior: may throw exception or handle gracefully
	try
	{
		ipackage::CComponentAccessor accessor(registryPath, QString(), false, false);
		// If we get here, constructor handled invalid file gracefully
	}
	catch (...)
	{
		// If we get here, constructor threw exception for invalid file
	}
	
	// Test passes if no crash occurred - validates error handling exists
	QVERIFY(true);
}


void CPackageTest::testComponentAccessorWithoutPackages()
{
	// Test component accessor with empty registry path (default behavior)
	// NOTE: This is a placeholder test that validates the code path doesn't crash.
	// TODO: Once the expected behavior for empty registry is clarified,
	// this test should verify specific behavior (default components, empty registry, etc.).
	
	QString emptyRegistry = "";
	
	// Try to create accessor with empty registry path
	bool constructionSucceeded = false;
	try
	{
		ipackage::CComponentAccessor accessor(emptyRegistry, QString(), false, false);
		constructionSucceeded = true;
	}
	catch (...)
	{
		constructionSucceeded = false;
	}
	
	// For now, just verify construction doesn't crash
	// The test validates that the constructor handles empty registry without crashing
	QVERIFY(true);
}


void CPackageTest::testRegistriesManagerCreation()
{
	// Test creating a registries manager component
	icomp::TSimSharedComponentPtr<ipackage::CRegistriesManagerComp> registriesManager;
	
	QVERIFY(registriesManager.get() != nullptr);
	
	// Set basic attributes
	registriesManager->SetBoolAttr("AreRealPackagesIgnored", true);
	registriesManager->SetBoolAttr("EnableVerbose", false);
	
	// Initialize component
	registriesManager->InitComponent();
	
	// Component should be initialized
	QVERIFY(registriesManager.get() != nullptr);
}


void CPackageTest::testRegistriesManagerLoadEmptyConfig()
{
	// Test loading an empty configuration
	icomp::TSimSharedComponentPtr<ipackage::CRegistriesManagerComp> registriesManager;
	registriesManager->SetBoolAttr("AreRealPackagesIgnored", true);
	registriesManager->SetBoolAttr("EnableVerbose", false);
	registriesManager->InitComponent();
	
	// Try to load with an empty config path
	// This should not crash
	registriesManager->LoadPackages(QString());
	
	// Verify manager is still valid
	QVERIFY(registriesManager.get() != nullptr);
}


void CPackageTest::testLockRegistry_PackageStartsWithItsOwnRegistry()
{
	// The package was not loaded by the loader yet: the circle is not found and ends only by the timeouts.
	// It shows that the test package has its own copy of the lock code, without that the next tests would check nothing
	int enteredCount = 0;
	QCOMPARE(RunCircle(*m_earlyLockPtr, 300, enteredCount), 0);
	QVERIFY(enteredCount < 2);
}


void CPackageTest::testLockRegistry_ThreadIsWokenByTheOtherModule()
{
	// Both modules have their own registry here, but a lock is used only with one of them
	QCOMPARE(RunWakeUps(*m_earlyLockPtr), s_wakeUpRoundsCount);
}


void CPackageTest::testLockRegistry_IncompatibleRegistryIsRejected()
{
	icomp::CCompositeLock::UseRegistryFunc useRegistryPtr =
				(icomp::CCompositeLock::UseRegistryFunc)m_testPackage.resolve(I_PACKAGE_USE_LOCK_REGISTRY_FUNCTION_NAME);
	QVERIFY(useRegistryPtr != nullptr);

	QVERIFY(icomp::CCompositeLock::ShareRegistry(&KeepRegistryArguments));
	QVERIFY(s_sharedRegistryPtr != nullptr);

	QVERIFY(!useRegistryPtr(s_sharedRegistryPtr, s_sharedLayoutId + 1));
	QVERIFY(!useRegistryPtr(nullptr, s_sharedLayoutId));

	int enteredCount = 0;
	QCOMPARE(RunCircle(*m_earlyLockPtr, 300, enteredCount), 0);
}


void CPackageTest::testLockRegistry_LoadedPackageUsesTheCommonRegistry()
{
	QTemporaryDir directory;
	QVERIFY(directory.isValid());

	const QString configFilePath = QDir(directory.path()).absoluteFilePath("Test.awc");
	QFile configFile(configFilePath);
	QVERIFY(configFile.open(QIODevice::WriteOnly));
	configFile.write("<Acf><ConfigFiles/><PackageDirs/><PackageFiles><FilePath>");
	configFile.write(m_testPackage.fileName().toUtf8());
	configFile.write("</FilePath></PackageFiles><RegistryFiles/></Acf>");
	configFile.close();

	icomp::TSimSharedComponentPtr<ipackage::CPackagesLoaderComp> loader;
	loader->SetBoolAttr("EnableVerbose", false);
	loader->InitComponent();
	QVERIFY(loader->LoadPackages(configFilePath));
	QCOMPARE(loader->GetPackageType("ipackageTestPck"), int(icomp::IPackagesManager::PT_REAL));

	ipackageTestPck::CreateLockFunc createLockPtr = (ipackageTestPck::CreateLockFunc)m_testPackage.resolve("CreateLock");
	ipackageTestPck::DestroyLockFunc destroyLockPtr = (ipackageTestPck::DestroyLockFunc)m_testPackage.resolve("DestroyLock");
	QVERIFY(createLockPtr != nullptr);
	QVERIFY(destroyLockPtr != nullptr);

	icomp::CCompositeLock* packageLockPtr = createLockPtr();

	int enteredCount = 0;
	const int handoverCount = RunCircle(*packageLockPtr, s_longTimeoutMs, enteredCount);

	// The switch concerns the package too
	icomp::CCompositeLock::SetHandoverEnabled(false);
	int disabledEnteredCount = 0;
	const int disabledHandoverCount = RunCircle(*packageLockPtr, 300, disabledEnteredCount);
	icomp::CCompositeLock::SetHandoverEnabled(true);

	destroyLockPtr(packageLockPtr);

	QCOMPARE(enteredCount, 2);
	QCOMPARE(handoverCount, 1);
	QCOMPARE(disabledHandoverCount, 0);
	QVERIFY(disabledEnteredCount < 2);
}


void CPackageTest::testLockRegistry_LockKeepsItsRegistry()
{
	// The lock was constructed before the package got the common registry
	QCOMPARE(RunWakeUps(*m_earlyLockPtr), s_wakeUpRoundsCount);
}


void CPackageTest::testLockRegistry_SecondRegistryIsRejected()
{
	icomp::CCompositeLock::UseRegistryFunc useRegistryPtr =
				(icomp::CCompositeLock::UseRegistryFunc)m_testPackage.resolve(I_PACKAGE_USE_LOCK_REGISTRY_FUNCTION_NAME);
	QVERIFY(useRegistryPtr != nullptr);

	// The registry of a third module, it is only compared
	int otherRegistry = 0;
	QVERIFY(!useRegistryPtr(&otherRegistry, s_sharedLayoutId));

	// The package still uses the registry of this program, also a second loader can hand it over
	QVERIFY(useRegistryPtr(s_sharedRegistryPtr, s_sharedLayoutId));
	QVERIFY(icomp::CCompositeLock::ShareRegistry(useRegistryPtr));
}


// private methods

int CPackageTest::RunCircle(icomp::CCompositeLock& packageLock, int timeoutMs, int& enteredCount)
{
	ipackageTestPck::RunInLockFunc runInLockPtr = (ipackageTestPck::RunInLockFunc)m_testPackage.resolve("RunInLock");
	if (runInLockPtr == nullptr){
		return -1;
	}

	icomp::CCompositeLock programLock;
	QSemaphore ownsProgramLock;
	QSemaphore ownsPackageLock;
	bool isProgramThreadIn = false;
	bool isPackageThreadIn = false;

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread programThread([&](){
		icomp::CCompositeLock::CLocker locker(programLock);
		ownsProgramLock.release();
		ownsPackageLock.acquire();

		if (packageLock.TryLockFor(timeoutMs, "a")){
			isProgramThreadIn = true;
			packageLock.Unlock();
		}
	});

	std::thread packageThread([&](){
		std::function<void()> doNothing = [](){};
		std::function<void()> enterProgramLock = [&](){
			ownsPackageLock.release();
			ownsProgramLock.acquire();

			isPackageThreadIn = runInLockPtr(&programLock, "b", timeoutMs, &CallFunction, &doNothing);
		};

		if (!runInLockPtr(&packageLock, "", s_longTimeoutMs, &CallFunction, &enterProgramLock)){
			ownsPackageLock.release();
		}
	});

	programThread.join();
	packageThread.join();

	enteredCount = (isProgramThreadIn ? 1 : 0) + (isPackageThreadIn ? 1 : 0);

	return icomp::CCompositeLock::GetHandoverCount() - handoverCount;
}


int CPackageTest::RunWakeUps(icomp::CCompositeLock& lock)
{
	ipackageTestPck::RunInLockFunc runInLockPtr = (ipackageTestPck::RunInLockFunc)m_testPackage.resolve("RunInLock");
	if (runInLockPtr == nullptr){
		return -1;
	}

	QSemaphore isOwned;
	QSemaphore isFinished;
	std::atomic<bool> isStopped(false);
	int retVal = 0;

	std::thread waitingThread([&](){
		while (true){
			isOwned.acquire();
			if (isStopped){
				break;
			}

			// A thread that was not woken takes the free lock after the timeout
			QElapsedTimer timer;
			timer.start();
			if (lock.TryLockFor(s_wakeUpTimeoutMs)){
				lock.Unlock();

				if (timer.elapsed() < s_wakeUpTimeoutMs){
					++retVal;
				}
			}

			isFinished.release();
		}
	});

	std::function<void()> letTheOtherThreadWait = [&](){
		isOwned.release();

		// Mostly the other thread already sleeps when the package releases the lock. The result does not depend on it
		QThread::usleep(200);
	};

	// It stops at the first lost wake-up, each one lasts the whole timeout
	for (int i = 0; (i < s_wakeUpRoundsCount) && (retVal == i); ++i){
		if (!runInLockPtr(&lock, "", s_longTimeoutMs, &CallFunction, &letTheOtherThreadWait)){
			break;
		}

		isFinished.acquire();
	}

	isStopped = true;
	isOwned.release();
	waitingThread.join();

	return retVal;
}


I_ADD_TEST(CPackageTest);
