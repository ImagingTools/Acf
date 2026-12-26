// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/Test/CCompositeLockTest.h>


// STL includes
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

// Qt includes
#include <QtCore/QElapsedTimer>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSemaphore>

// ACF includes
#include <itest/CStandardTestExecutor.h>
#include <icomp/CCompositeLock.h>


constexpr int s_longTimeoutMs = 10000;
constexpr int s_shortTimeoutMs = 400;

/**
	Timeout of a wait that has to last until another thread has been let in, and to expire while that thread is inside.
	With a correct lock such a test fails only if the other thread needs longer than this to wait for its lock, too.
*/
constexpr int s_enterTimeoutMs = 1000;

/**
	Time in which a wrong lock could let a thread through that must keep waiting.
	A correct lock passes the tests regardless of it and of the load of the machine.
*/
constexpr int s_observationMs = 100;


namespace icomp
{


/**
	Lets the tests see the threads that wait for a lock, to bring them into a defined order without sleeping.
	A thread is counted when it is registered as waiting. The next thread that waits for a lock of the same binary is
	registered after it, so the last one closes the circle.
*/
class CCompositeLockTestAccess
{
public:
	/**
		Waits until at least the given number of threads waits for the lock.
	*/
	static bool WaitForWaiters(const CCompositeLock& lock, int count)
	{
		return WaitForCount(lock, [count](int waitingCount){ return waitingCount >= count; });
	}

	/**
		Waits until no thread waits to enter the lock. A thread whose wait has timed out is not counted any more,
		even if it stays in \c TryLockFor() as a suspended owner.
	*/
	static bool WaitForNoWaiters(const CCompositeLock& lock)
	{
		return WaitForCount(lock, [](int waitingCount){ return waitingCount == 0; });
	}

private:
	template <class Condition>
	static bool WaitForCount(const CCompositeLock& lock, Condition isReached)
	{
		QElapsedTimer timer;
		timer.start();
		while (!isReached(lock.m_waitingCount.load())){
			if (timer.elapsed() >= s_longTimeoutMs){
				return false;
			}

			std::this_thread::yield();
		}

		return true;
	}
};


} // namespace icomp


using icomp::CCompositeLockTestAccess;


void CCompositeLockTest::cleanup()
{
	icomp::CCompositeLock::SetHandoverEnabled(true);
}


void CCompositeLockTest::testLock_IsRecursive()
{
	icomp::CCompositeLock lock;

	lock.Lock();
	lock.Lock("a");
	QVERIFY(lock.TryLockFor(0));

	lock.Unlock();
	lock.Unlock();
	lock.Unlock();

	// It is free again: another thread takes it at once
	std::atomic<bool> isTaken(false);
	std::thread thread([&lock, &isTaken](){
		isTaken = lock.TryLockFor(s_longTimeoutMs);
		if (isTaken){
			lock.Unlock();
		}
	});
	thread.join();

	QVERIFY(isTaken);
}


void CCompositeLockTest::testLock_ExcludesThreads()
{
	icomp::CCompositeLock lock;
	std::atomic<int> inside(0);
	std::atomic<int> maxInside(0);
	int counter = 0;

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::vector<std::thread> threads;
	for (int threadIndex = 0; threadIndex < 6; ++threadIndex){
		threads.emplace_back([&](){
			for (int i = 0; i < 2000; ++i){
				icomp::CCompositeLock::CLocker locker(lock);
				icomp::CCompositeLock::CLocker nestedLocker(lock);

				const int now = ++inside;
				int expected = maxInside;
				while (now > expected && !maxInside.compare_exchange_weak(expected, now)){
				}

				++counter;

				--inside;
			}
		});
	}

	for (std::thread& thread : threads){
		thread.join();
	}

	QCOMPARE(maxInside.load(), 1);
	QCOMPARE(counter, 12000);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount);
}


void CCompositeLockTest::testLock_TimesOutWhileAnotherThreadOwnsIt()
{
	icomp::CCompositeLock lock;

	QSemaphore isOwned;
	QSemaphore isReleased;
	std::thread owner([&](){
		lock.Lock();
		isOwned.release();
		isReleased.acquire();
		lock.Unlock();
	});

	isOwned.acquire();

	// The observations are checked after the owner has finished: a failed check must not leave a joinable thread
	QElapsedTimer timer;
	timer.start();
	const bool isLocked = lock.TryLockFor(200);
	const qint64 elapsedMs = timer.elapsed();
	if (isLocked){
		lock.Unlock();
	}

	isReleased.release();
	owner.join();

	QVERIFY(!isLocked);
	QVERIFY(elapsedMs >= 150);

	// A timeout leaves the lock usable
	QVERIFY(lock.TryLockFor(s_longTimeoutMs));
	lock.Unlock();
}


void CCompositeLockTest::testLock_ReleasedLockIsTakenByAWaitingThread()
{
	icomp::CCompositeLock lock;

	lock.Lock();

	std::atomic<bool> isTaken(false);
	std::thread waiter([&](){
		isTaken = lock.TryLockFor(s_longTimeoutMs);
		if (isTaken){
			lock.Unlock();
		}
	});

	const bool isWaiting = CCompositeLockTestAccess::WaitForWaiters(lock, 1);
	const bool isTakenWhileOwned = isTaken;

	lock.Unlock();
	waiter.join();

	QVERIFY(isWaiting);
	QVERIFY(!isTakenWhileOwned);
	QVERIFY(isTaken);
}


int CCompositeLockTest::RunTwoLocksCircle(bool isFirstThreadWaitingFirst, int firstTimeoutMs, QString& order)
{
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<int> gotLock(0);
	QMutex orderMutex;

	auto addEvent = [&order, &orderMutex](const QString& event){
		QMutexLocker locker(&orderMutex);
		order += event + QStringLiteral(" ");
	};

	std::thread first([&](){
		lockX.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockX, "E");

			firstOwns.release();
			secondOwns.acquire();

			if (!isFirstThreadWaitingFirst){
				CCompositeLockTestAccess::WaitForWaiters(lockX, 1);
			}

			if (lockY.TryLockFor(firstTimeoutMs, "D")){
				++gotLock;

				addEvent(QStringLiteral("first-in-Y"));
				lockY.Unlock();
			}
		}

		addEvent(QStringLiteral("first-releases-X"));
		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockY, "C");

			secondOwns.release();
			firstOwns.acquire();

			if (isFirstThreadWaitingFirst){
				CCompositeLockTestAccess::WaitForWaiters(lockY, 1);
			}

			if (lockX.TryLockFor(s_longTimeoutMs, "E")){
				++gotLock;

				addEvent(QStringLiteral("second-in-X"));
				lockX.Unlock();
			}
		}

		addEvent(QStringLiteral("second-releases-Y"));
		lockY.Unlock();
	});

	// The owners release the locks they took before the circle only when they finish, which is after the waits
	first.join();
	second.join();

	return gotLock;
}


void CCompositeLockTest::testCircle_TwoLocksAreResolvedWhenTheFirstThreadWaitsFirst()
{
	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	QString order;
	QCOMPARE(RunTwoLocksCircle(true, s_longTimeoutMs, order), 2);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


void CCompositeLockTest::testCircle_TwoLocksAreResolvedWhenTheSecondThreadWaitsFirst()
{
	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	QString order;
	QCOMPARE(RunTwoLocksCircle(false, s_longTimeoutMs, order), 2);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


void CCompositeLockTest::testCircle_ThreeLocksAreResolved()
{
	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	icomp::CCompositeLock locks[3];
	QSemaphore owns;
	QSemaphore go;
	std::atomic<int> gotLock(0);

	std::vector<std::thread> threads;
	for (int index = 0; index < 3; ++index){
		threads.emplace_back([&, index](){
			locks[index].Lock();

			{
				icomp::CCompositeLock::CCreationScope creation(locks[index], QByteArray::number(index));

				owns.release();
				go.acquire();

				if (locks[(index + 1) % 3].TryLockFor(s_longTimeoutMs, "wanted")){
					++gotLock;

					locks[(index + 1) % 3].Unlock();
				}
			}

			locks[index].Unlock();
		});
	}

	owns.acquire(3);
	go.release(3);

	for (std::thread& thread : threads){
		thread.join();
	}

	QCOMPARE(gotLock.load(), 3);
	QVERIFY(icomp::CCompositeLock::GetHandoverCount() > handoverCount);
}


void CCompositeLockTest::testCircle_RealCircularDependencyIsNotResolved()
{
	// The first thread needs 'C' that the second one creates, and the second one needs 'E' that the first one creates
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<int> gotLock(0);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockX.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockX, "E");

			firstOwns.release();
			secondOwns.acquire();

			if (lockY.TryLockFor(s_shortTimeoutMs, "C")){
				++gotLock;

				lockY.Unlock();
			}
		}

		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockY, "C");

			secondOwns.release();
			firstOwns.acquire();

			if (lockX.TryLockFor(s_shortTimeoutMs, "E")){
				++gotLock;

				lockX.Unlock();
			}
		}

		lockY.Unlock();
	});

	first.join();
	second.join();

	// A hand-over would let both threads in. Without it the thread whose wait times out first
	// releases its lock, so the other one may get its lock after that, but not both.
	QVERIFY(gotLock.load() <= 1);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount);
}


void CCompositeLockTest::testCircle_DisabledHandoverKeepsTheWait()
{
	icomp::CCompositeLock::SetHandoverEnabled(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	// The first thread times out, releases X, and only then the second thread gets X
	QString order;
	QCOMPARE(RunTwoLocksCircle(true, s_shortTimeoutMs, order), 1);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount);
	QVERIFY2(!order.contains(QStringLiteral("first-in-Y")), qPrintable(order));
	QVERIFY2(order.indexOf(QStringLiteral("first-releases-X")) < order.indexOf(QStringLiteral("second-in-X")), qPrintable(order));
}


void CCompositeLockTest::testCircle_EnteredThreadFinishesBeforeTheOwnerContinues()
{
	QString order;
	QCOMPARE(RunTwoLocksCircle(true, s_longTimeoutMs, order), 2);

	// The thread that got into the lock of the suspended owner leaves it before the owner goes on:
	// the second thread gets X only after the first one has released X
	QVERIFY2(order.indexOf(QStringLiteral("first-in-Y")) < order.indexOf(QStringLiteral("second-in-X")), qPrintable(order));
	QVERIFY2(order.indexOf(QStringLiteral("first-releases-X")) < order.indexOf(QStringLiteral("second-in-X")), qPrintable(order));
}


void CCompositeLockTest::testNoCircle_ManyThreadsNeverHandOver()
{
	constexpr int lockCount = 6;
	constexpr int threadCount = 8;

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	icomp::CCompositeLock locks[lockCount];
	std::atomic<int> inside[lockCount];
	std::atomic<int> maxInside(0);
	for (std::atomic<int>& counter : inside){
		counter = 0;
	}

	std::vector<std::thread> threads;
	for (int threadIndex = 0; threadIndex < threadCount; ++threadIndex){
		threads.emplace_back([&, threadIndex](){
			QRandomGenerator random(static_cast<quint32>(threadIndex + 1));
			for (int i = 0; i < 1500; ++i){
				// The locks are taken in the order of their numbers, so there is no circle
				bool isTaken[lockCount] = {};
				for (int lockIndex = 0; lockIndex < lockCount; ++lockIndex){
					if (random.bounded(2) == 0){
						continue;
					}

					locks[lockIndex].Lock(QByteArray::number(lockIndex));
					isTaken[lockIndex] = true;

					const int now = ++inside[lockIndex];
					int expected = maxInside;
					while (now > expected && !maxInside.compare_exchange_weak(expected, now)){
					}
				}

				for (int lockIndex = lockCount - 1; lockIndex >= 0; --lockIndex){
					if (isTaken[lockIndex]){
						--inside[lockIndex];

						locks[lockIndex].Unlock();
					}
				}
			}
		});
	}

	for (std::thread& thread : threads){
		thread.join();
	}

	QCOMPARE(maxInside.load(), 1);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount);
}


void CCompositeLockTest::testNested_ComponentOfTheSuspendedOwnerIsNotGivenOut()
{
	// The first thread owns X and creates 'E' in it, the second one owns Y and creates 'C' in it.
	// The second thread enters X above the suspended first one to get 'D', and then needs 'E' too.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<bool> isEnteredAboveOwner(false);
	std::atomic<bool> isOwnComponentFree(true);
	std::atomic<bool> isOwnerComponentBusy(false);
	std::atomic<bool> isComponentOfOwnerFree(false);

	std::thread first([&](){
		lockX.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockX, "E");

			// The owner itself may use what it is creating (recursion of one thread)
			isComponentOfOwnerFree = !lockX.IsCreatedBySuspendedOwner("E");

			firstOwns.release();
			secondOwns.acquire();

			lockY.Lock("C");
			lockY.Unlock();
		}

		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockY, "C");

			secondOwns.release();
			firstOwns.acquire();

			// Let the first thread wait for Y before
			CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

			lockX.Lock("D");
			isEnteredAboveOwner = true;

			isOwnComponentFree = !lockX.IsCreatedBySuspendedOwner("D");

			lockX.Lock("E");
			isOwnerComponentBusy = lockX.IsCreatedBySuspendedOwner("E");
			lockX.Unlock();

			lockX.Unlock();
		}

		lockY.Unlock();
	});

	first.join();
	second.join();

	QVERIFY(isComponentOfOwnerFree);
	QVERIFY(isEnteredAboveOwner);
	QVERIFY(isOwnComponentFree);
	QVERIFY(isOwnerComponentBusy);
}


namespace
{


std::atomic<int> s_criticalCount(0);
std::mutex s_loggerLockMutex;
std::shared_ptr<icomp::CCompositeLock> s_loggerLockPtr;


std::shared_ptr<icomp::CCompositeLock> GetLoggerLock()
{
	std::lock_guard<std::mutex> guard(s_loggerLockMutex);

	return s_loggerLockPtr;
}


void SetLoggerLock(const std::shared_ptr<icomp::CCompositeLock>& lockPtr)
{
	std::lock_guard<std::mutex> guard(s_loggerLockMutex);

	s_loggerLockPtr = lockPtr;
}


void LockingMessageHandler(QtMsgType type, const QMessageLogContext& /*context*/, const QString& /*message*/)
{
	if (type == QtCriticalMsg){
		++s_criticalCount;
	}

	// As a log consumer that lives in a composite. The lock is held by another thread,
	// so the call goes through the slow path, which needs the registry mutex.
	std::shared_ptr<icomp::CCompositeLock> loggerLockPtr = GetLoggerLock();
	if (loggerLockPtr && loggerLockPtr->TryLockFor(0, "logger")){
		loggerLockPtr->Unlock();
	}
}


} // namespace


void CCompositeLockTest::testMessages_AreWrittenWithoutTheRegistryMutex()
{
	s_criticalCount = 0;

	// The test thread holds the lock of the logger for the whole test
	auto loggerLockPtr = std::make_shared<icomp::CCompositeLock>();
	loggerLockPtr->Lock();
	SetLoggerLock(loggerLockPtr);

	// A real circular dependency: the first thread needs 'C' that the second one creates and vice versa
	auto lockX = std::make_shared<icomp::CCompositeLock>();
	auto lockY = std::make_shared<icomp::CCompositeLock>();
	auto firstOwns = std::make_shared<QSemaphore>();
	auto secondOwns = std::make_shared<QSemaphore>();
	auto finished = std::make_shared<QSemaphore>();

	QtMessageHandler previousHandler = qInstallMessageHandler(LockingMessageHandler);

	std::thread first([=](){
		lockX->Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(*lockX, "E");

			firstOwns->release();
			secondOwns->acquire();

			// It gets Y after the second thread has given up
			if (lockY->TryLockFor(s_longTimeoutMs, "C")){
				lockY->Unlock();
			}
		}

		lockX->Unlock();

		finished->release();
	});

	std::thread second([=](){
		lockY->Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(*lockY, "C");

			secondOwns->release();
			firstOwns->acquire();

			// The second thread closes the circle
			CCompositeLockTestAccess::WaitForWaiters(*lockY, 1);

			if (lockX->TryLockFor(s_shortTimeoutMs, "E")){
				lockX->Unlock();
			}
		}

		lockY->Unlock();

		finished->release();
	});

	// A message handler called under the registry mutex would never return
	const bool isFinished = finished->tryAcquire(2, s_longTimeoutMs);

	qInstallMessageHandler(previousHandler);
	SetLoggerLock(nullptr);

	if (!isFinished){
		// The threads hang with the registry mutex locked, the following tests could not run
		qFatal("The message handler could not use a composite lock: the messages are written under the registry mutex");
	}

	first.join();
	second.join();

	loggerLockPtr->Unlock();

	QVERIFY(s_criticalCount.load() > 0);
}


void CCompositeLockTest::testExclusive_OwnerInExclusiveScopeIsNotEntered()
{
	// The first thread owns X in an exclusive scope (e.g. tearing the composite down) and waits for Y.
	// The second thread owns Y, creates 'C' in it and needs 'D' of X: it must not enter X, and the first one needs 'C',
	// so the circle stays until the wait of the first thread times out.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<bool> isSecondInX(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockX.Lock();

		{
			icomp::CCompositeLock::CExclusiveScope exclusive(lockX);

			firstOwns.release();
			secondOwns.acquire();

			// The first thread closes the circle, its wait is the one that times out
			CCompositeLockTestAccess::WaitForWaiters(lockX, 1);

			if (lockY.TryLockFor(s_shortTimeoutMs, "C")){
				lockY.Unlock();
			}
		}

		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockY, "C");

			secondOwns.release();
			firstOwns.acquire();

			if (lockX.TryLockFor(s_longTimeoutMs, "D")){
				isSecondInX = true;
				lockX.Unlock();
			}
		}

		lockY.Unlock();
	});

	first.join();
	second.join();

	// The second thread got X only after the first one had given it up
	QVERIFY(isSecondInX);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount);
}


void CCompositeLockTest::testExclusive_ThreadWithoutComponentIdIsNotLetIn()
{
	// The same circle as in RunTwoLocksCircle(), but the second thread waits for X without a subcomponent ID
	// (e.g. to change the context of the composite): only the first thread may be let in
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<bool> isFirstInY(false);
	std::atomic<bool> isSecondInXBeforeFirstLeft(false);
	std::atomic<bool> hasFirstReleasedX(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockX.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockX, "E");

			firstOwns.release();
			secondOwns.acquire();

			if (lockY.TryLockFor(s_longTimeoutMs, "D")){
				isFirstInY = true;
				lockY.Unlock();
			}
		}

		hasFirstReleasedX = true;
		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		secondOwns.release();
		firstOwns.acquire();

		// The second thread closes the circle, so it is the first candidate for the hand-over
		CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

		if (lockX.TryLockFor(s_longTimeoutMs)){
			isSecondInXBeforeFirstLeft = !hasFirstReleasedX;
			lockX.Unlock();
		}

		lockY.Unlock();
	});

	first.join();
	second.join();

	QVERIFY(isFirstInY);
	QVERIFY(!isSecondInXBeforeFirstLeft);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


void CCompositeLockTest::testRegistry_ConcurrentFirstUseSharesOneRegistry()
{
	// The locks constructed by the threads of one binary use the same registry, even if the threads construct them
	// at the same time. It is the first test, so the registry is created here (with MSVC the local statics are not thread-safe).
	// With split registries the circle of the first and the last lock would not be found: the test would wait until the timeouts.
	constexpr int threadCount = 8;

	std::vector<std::unique_ptr<icomp::CCompositeLock>> locks(threadCount);

	QSemaphore started;
	std::atomic<bool> isConstructing(false);

	std::vector<std::thread> threads;
	for (int threadIndex = 0; threadIndex < threadCount; ++threadIndex){
		threads.emplace_back([&locks, &started, &isConstructing, threadIndex](){
			started.release();

			while (!isConstructing.load()){
				std::this_thread::yield();
			}

			locks[threadIndex].reset(new icomp::CCompositeLock);
		});
	}

	started.acquire(threadCount);
	isConstructing.store(true);

	for (std::thread& thread : threads){
		thread.join();
	}

	icomp::CCompositeLock& firstLock = *locks.front();
	icomp::CCompositeLock& lastLock = *locks.back();

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	QSemaphore owned;
	QSemaphore waiting;
	std::atomic<int> gotLock(0);

	auto runOwner = [&owned, &waiting, &gotLock](icomp::CCompositeLock& ownLock, icomp::CCompositeLock& otherLock, const QByteArray& wantedId){
		icomp::CCompositeLock::CLocker locker(ownLock);

		owned.release();
		waiting.acquire();

		if (otherLock.TryLockFor(s_longTimeoutMs, wantedId)){
			++gotLock;

			otherLock.Unlock();
		}
	};

	QElapsedTimer timer;
	timer.start();

	std::thread firstThread([&](){ runOwner(firstLock, lastLock, "last"); });
	std::thread lastThread([&](){ runOwner(lastLock, firstLock, "first"); });

	owned.acquire(2);
	waiting.release(2);

	firstThread.join();
	lastThread.join();

	QCOMPARE(gotLock.load(), 2);
	QVERIFY(icomp::CCompositeLock::GetHandoverCount() > handoverCount);
	QVERIFY(timer.elapsed() < s_longTimeoutMs / 2);
}


void CCompositeLockTest::testTimeout_SuspendedOwnerWaitsUntilTheEnteredThreadLeaves()
{
	// The first thread owns X and waits for Y with a timeout, the second one owns Y and enters X above the first one.
	// The wait of the first one times out while the second one is still in X.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<bool> isSecondInX(false);
	std::atomic<bool> wasSecondInXWhenFirstContinued(true);
	std::atomic<bool> isFirstLockTaken(true);
	std::atomic<bool> hasFirstTimedOut(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockX.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockX, "E");

			firstOwns.release();
			secondOwns.acquire();

			isFirstLockTaken = lockY.TryLockFor(s_enterTimeoutMs, "C");
			if (isFirstLockTaken){
				lockY.Unlock();
			}

			wasSecondInXWhenFirstContinued = isSecondInX.load();
		}

		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		{
			// The first thread waits for 'C', so only the second one can be let in
			icomp::CCompositeLock::CCreationScope creation(lockY, "C");

			secondOwns.release();
			firstOwns.acquire();

			// Let the first thread wait for Y before
			CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

			lockX.Lock("D");
			isSecondInX = true;

			// Leave X some time after the wait of the first thread has timed out
			hasFirstTimedOut = CCompositeLockTestAccess::WaitForNoWaiters(lockY);
			QThread::msleep(s_observationMs);

			isSecondInX = false;
			lockX.Unlock();
		}

		lockY.Unlock();
	});

	first.join();
	second.join();

	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QVERIFY(hasFirstTimedOut);
	QVERIFY(!isFirstLockTaken);
	QVERIFY(!wasSecondInXWhenFirstContinued);
}


void CCompositeLockTest::testChain_SuspendedOwnerWaitsWhenItsLockIsReleasedByATimeout()
{
	// The circle of three threads: the first one owns L and waits for M, the second one owns M and waits for K
	// with a timeout, the third one owns K and enters L above the first one. When the wait of the second thread times out,
	// it releases M, but the first thread must not continue in L before the third one leaves L.
	icomp::CCompositeLock lockL;
	icomp::CCompositeLock lockM;
	icomp::CCompositeLock lockK;
	QSemaphore owns;
	QSemaphore go;
	QSemaphore releasedM;
	QString order;
	QMutex orderMutex;

	auto addEvent = [&order, &orderMutex](const QString& event){
		QMutexLocker locker(&orderMutex);
		order += event + QStringLiteral(" ");
	};

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockL.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockL, "E");

			owns.release();
			go.acquire();

			lockM.Lock("m");
			addEvent(QStringLiteral("first-continues"));
			lockM.Unlock();
		}

		lockL.Unlock();
	});

	std::thread second([&](){
		lockM.Lock();

		{
			// The first thread waits for 'm', so it cannot be let in
			icomp::CCompositeLock::CCreationScope creation(lockM, "m");

			owns.release();
			go.acquire();

			CCompositeLockTestAccess::WaitForWaiters(lockM, 1);

			if (lockK.TryLockFor(s_enterTimeoutMs, "k")){
				lockK.Unlock();
			}
		}

		addEvent(QStringLiteral("second-releases-M"));
		lockM.Unlock();
		releasedM.release();
	});

	std::thread third([&](){
		lockK.Lock();

		{
			// The second thread waits for 'k', so it cannot be let in
			icomp::CCompositeLock::CCreationScope creation(lockK, "k");

			owns.release();
			go.acquire();

			// The third thread closes the circle and is let in
			CCompositeLockTestAccess::WaitForWaiters(lockK, 1);

			lockL.Lock("D");

			// Leave L some time after M has been released
			releasedM.tryAcquire(1, s_longTimeoutMs);
			QThread::msleep(s_observationMs);

			addEvent(QStringLiteral("third-leaves-L"));
			lockL.Unlock();
		}

		lockK.Unlock();
	});

	owns.acquire(3);
	go.release(3);

	first.join();
	second.join();
	third.join();

	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QVERIFY2(order.indexOf(QStringLiteral("second-releases-M")) < order.indexOf(QStringLiteral("third-leaves-L")), qPrintable(order));
	QVERIFY2(order.indexOf(QStringLiteral("third-leaves-L")) < order.indexOf(QStringLiteral("first-continues")), qPrintable(order));
}


namespace
{


std::atomic<int> s_countedCriticalCount(0);


void CountingMessageHandler(QtMsgType type, const QMessageLogContext& /*context*/, const QString& /*message*/)
{
	if (type == QtCriticalMsg){
		++s_countedCriticalCount;
	}
}


std::atomic<icomp::CCompositeLock*> s_handoverWarningLockPtr(nullptr);
std::atomic<bool> s_hasHandoverWarningHandlerLocked(false);


/**
	Locks a composite of the suspended owner without a subcomponent ID when the hand-over warning is written.
*/
void HandoverWarningMessageHandler(QtMsgType type, const QMessageLogContext& /*context*/, const QString& message)
{
	if ((type != QtWarningMsg) || !message.contains(QStringLiteral("entered a composite"))){
		return;
	}

	icomp::CCompositeLock* lockPtr = s_handoverWarningLockPtr.exchange(nullptr);
	if ((lockPtr != nullptr) && lockPtr->TryLockFor(s_longTimeoutMs)){
		s_hasHandoverWarningHandlerLocked = true;
		lockPtr->Unlock();
	}
}


} // namespace


void CCompositeLockTest::testCircle_RestoredOwnerIsLetInAgain()
{
	// The first thread owns L and N (creating 'E' in N) and waits for M. The third thread owns M and waits for P of
	// the second thread, which closes the circle by waiting for L: it enters L above the first thread.
	// It releases P, and the third thread then waits for 'E' in N: this circle cannot be resolved while the first
	// thread is a suspended owner. When the second thread leaves L, the first thread must be let into M.
	icomp::CCompositeLock lockL;
	icomp::CCompositeLock lockM;
	icomp::CCompositeLock lockN;
	icomp::CCompositeLock lockP;

	QSemaphore owns;
	QSemaphore start;
	std::atomic<bool> isFirstInM(false);
	std::atomic<bool> isSecondInL(false);
	std::atomic<bool> isThirdInN(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockL.Lock();
		lockN.Lock();

		{
			icomp::CCompositeLock::CCreationScope creation(lockN, "E");

			owns.release();
			start.acquire();

			if (lockM.TryLockFor(s_longTimeoutMs, "m")){
				isFirstInM = true;
				lockM.Unlock();
			}
		}

		lockN.Unlock();
		lockL.Unlock();
	});

	std::thread second([&](){
		lockP.Lock();

		owns.release();
		start.acquire();

		// The second thread closes the circle, so it is let in
		CCompositeLockTestAccess::WaitForWaiters(lockP, 1);

		if (lockL.TryLockFor(s_longTimeoutMs, "x")){
			isSecondInL = true;

			lockP.Unlock();

			// The third thread starts waiting for 'E'
			CCompositeLockTestAccess::WaitForWaiters(lockN, 1);

			lockL.Unlock();
		}
		else{
			lockP.Unlock();
		}
	});

	std::thread third([&](){
		lockM.Lock();

		owns.release();
		start.acquire();

		// The first thread waits before
		CCompositeLockTestAccess::WaitForWaiters(lockM, 1);

		if (lockP.TryLockFor(s_longTimeoutMs, "p")){
			lockP.Unlock();
		}

		if (lockN.TryLockFor(s_longTimeoutMs, "E")){
			isThirdInN = true;
			lockN.Unlock();
		}

		lockM.Unlock();
	});

	owns.acquire(3);

	// The circle of the first and the third thread is resolved when the second thread leaves L:
	// it must not be reported as a circular dependency
	s_countedCriticalCount = 0;
	QtMessageHandler previousHandler = qInstallMessageHandler(CountingMessageHandler);

	QElapsedTimer timer;
	timer.start();

	start.release(3);

	first.join();
	second.join();
	third.join();

	qInstallMessageHandler(previousHandler);

	QVERIFY(isSecondInL);
	QVERIFY(isFirstInM);
	QVERIFY(isThirdInN);
	QVERIFY(timer.elapsed() < s_longTimeoutMs / 2);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 2);
	QCOMPARE(s_countedCriticalCount.load(), 0);
}


void CCompositeLockTest::testCircle_SuspendedOwnerDoesNotTakeItsLockBeforeItContinues()
{
	// The first thread owns X and waits for Y of the second thread, which enters X above it, releases Y
	// and then needs Y again, without a subcomponent ID. The suspended first thread must not take Y in the meantime.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;

	QSemaphore owns;
	QSemaphore start;
	std::atomic<bool> isFirstInY(false);
	std::atomic<bool> isSecondInX(false);
	std::atomic<bool> isSecondInYAgain(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockX.Lock();

		owns.release();
		start.acquire();

		if (lockY.TryLockFor(s_longTimeoutMs, "y")){
			isFirstInY = true;
			lockY.Unlock();
		}

		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		owns.release();
		start.acquire();

		// The second thread closes the circle, so it is let in
		CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

		if (lockX.TryLockFor(s_longTimeoutMs, "x")){
			isSecondInX = true;

			lockY.Unlock();

			// The first thread is woken by the release of Y, it has some time to take it
			QThread::msleep(s_observationMs);

			if (lockY.TryLockFor(s_longTimeoutMs)){
				isSecondInYAgain = true;
				lockY.Unlock();
			}

			lockX.Unlock();
		}
		else{
			lockY.Unlock();
		}
	});

	owns.acquire(2);

	QElapsedTimer timer;
	timer.start();

	start.release(2);

	first.join();
	second.join();

	QVERIFY(isSecondInX);
	QVERIFY(isSecondInYAgain);
	QVERIFY(isFirstInY);
	QVERIFY(timer.elapsed() < s_longTimeoutMs / 2);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


void CCompositeLockTest::testCircle_EnablingHandoverResolvesTheWaitingCircle()
{
	// The threads wait in a circle while the hand-over is disabled, and continue when it is enabled
	icomp::CCompositeLock::SetHandoverEnabled(false);

	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	std::atomic<bool> isFirstInY(false);
	std::atomic<bool> isSecondInX(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread first([&](){
		lockX.Lock();

		firstOwns.release();
		secondOwns.acquire();

		if (lockY.TryLockFor(s_longTimeoutMs, "D")){
			isFirstInY = true;
			lockY.Unlock();
		}

		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		secondOwns.release();
		firstOwns.acquire();

		if (lockX.TryLockFor(s_longTimeoutMs, "E")){
			isSecondInX = true;
			lockX.Unlock();
		}

		lockY.Unlock();
	});

	const bool isCircleClosed =
				CCompositeLockTestAccess::WaitForWaiters(lockX, 1) &&
				CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

	QElapsedTimer timer;
	timer.start();

	icomp::CCompositeLock::SetHandoverEnabled(true);

	first.join();
	second.join();

	QVERIFY(isCircleClosed);
	QVERIFY(isFirstInY);
	QVERIFY(isSecondInX);
	QVERIFY(timer.elapsed() < s_longTimeoutMs / 2);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


void CCompositeLockTest::testMessages_HandoverWarningIsWrittenAfterLeaving()
{
	// The first thread owns X and Z and waits for Y of the second thread, which enters X above it.
	// The message handler of the hand-over warning locks Z without a subcomponent ID: this works only if the
	// warning is written after the second thread has left X, when the first thread can continue.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	icomp::CCompositeLock lockZ;

	QSemaphore owns;
	QSemaphore start;
	std::atomic<bool> isFirstInY(false);
	std::atomic<bool> isSecondInX(false);

	s_hasHandoverWarningHandlerLocked = false;
	s_handoverWarningLockPtr = &lockZ;

	QtMessageHandler previousHandler = qInstallMessageHandler(HandoverWarningMessageHandler);

	std::thread first([&](){
		lockX.Lock();
		lockZ.Lock();

		owns.release();
		start.acquire();

		if (lockY.TryLockFor(s_longTimeoutMs, "y")){
			isFirstInY = true;
			lockY.Unlock();
		}

		lockZ.Unlock();
		lockX.Unlock();
	});

	std::thread second([&](){
		lockY.Lock();

		owns.release();
		start.acquire();

		// The second thread closes the circle, so it is let in
		CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

		if (lockX.TryLockFor(s_longTimeoutMs, "x")){
			isSecondInX = true;
			lockX.Unlock();
		}

		lockY.Unlock();
	});

	owns.acquire(2);

	QElapsedTimer timer;
	timer.start();

	start.release(2);

	first.join();
	second.join();

	qInstallMessageHandler(previousHandler);
	s_handoverWarningLockPtr = nullptr;

	QVERIFY(isSecondInX);
	QVERIFY(isFirstInY);
	QVERIFY(s_hasHandoverWarningHandlerLocked);
	QVERIFY(timer.elapsed() < s_longTimeoutMs / 2);
}


void CCompositeLockTest::testFastPath_ManyThreadsWithOwnLocks()
{
	constexpr int threadCount = 8;
	constexpr int iterationCount = 100000;

	icomp::CCompositeLock sharedLock;
	icomp::CCompositeLock ownLocks[threadCount];
	int sharedCounter = 0;
	int ownCounters[threadCount] = {};

	std::vector<std::thread> threads;
	for (int threadIndex = 0; threadIndex < threadCount; ++threadIndex){
		threads.emplace_back([&, threadIndex](){
			for (int i = 0; i < iterationCount; ++i){
				icomp::CCompositeLock::CLocker ownLocker(ownLocks[threadIndex], "own");
				icomp::CCompositeLock::CLocker nestedLocker(ownLocks[threadIndex]);

				++ownCounters[threadIndex];

				if ((i % 16) == 0){
					icomp::CCompositeLock::CLocker sharedLocker(sharedLock);

					++sharedCounter;
				}
			}
		});
	}

	for (std::thread& thread : threads){
		thread.join();
	}

	for (int counter : ownCounters){
		QCOMPARE(counter, iterationCount);
	}

	QCOMPARE(sharedCounter, threadCount * ((iterationCount + 15) / 16));
}


namespace
{


QMutex s_criticalMessagesMutex;
QStringList s_criticalMessages;


void CollectingMessageHandler(QtMsgType type, const QMessageLogContext& /*context*/, const QString& message)
{
	if (type == QtCriticalMsg){
		QMutexLocker locker(&s_criticalMessagesMutex);

		s_criticalMessages.append(message);
	}
}


QStringList TakeCriticalMessages()
{
	QMutexLocker locker(&s_criticalMessagesMutex);

	QStringList messages;
	messages.swap(s_criticalMessages);

	return messages;
}


} // namespace


void CCompositeLockTest::testExclusive_EnteredThreadIsReportedWhenItChangesTheComposite()
{
	// The first thread owns X, creates 'E' in it and waits for Y without a subcomponent ID, so only the second thread
	// can be let in, whichever thread closes the circle. The second thread enters X above the first one and changes X
	// as a whole: it is reported once for its nested scopes, the scope of the owner itself is not reported.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore owns;
	QSemaphore start;
	std::atomic<bool> isFirstInY(false);
	std::atomic<bool> isSecondInX(false);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	TakeCriticalMessages();
	QtMessageHandler previousHandler = qInstallMessageHandler(CollectingMessageHandler);

	std::thread first([&](){
		icomp::CCompositeLock::CLocker lockerX(lockX);

		{
			icomp::CCompositeLock::CExclusiveScope exclusive(lockX);
		}

		icomp::CCompositeLock::CCreationScope creation(lockX, "E");

		owns.release();
		start.acquire();

		if (lockY.TryLockFor(s_longTimeoutMs)){
			isFirstInY = true;
			lockY.Unlock();
		}
	});

	std::thread second([&](){
		icomp::CCompositeLock::CLocker lockerY(lockY);

		owns.release();
		start.acquire();

		if (lockX.TryLockFor(s_longTimeoutMs, "F")){
			isSecondInX = true;

			{
				icomp::CCompositeLock::CExclusiveScope exclusive(lockX);
				icomp::CCompositeLock::CExclusiveScope nestedExclusive(lockX);
			}

			lockX.Unlock();
		}
	});

	owns.acquire(2);

	QElapsedTimer timer;
	timer.start();

	start.release(2);

	first.join();
	second.join();

	qInstallMessageHandler(previousHandler);

	const QStringList messages = TakeCriticalMessages();

	QVERIFY(isSecondInX);
	QVERIFY(isFirstInY);
	QVERIFY(timer.elapsed() < s_longTimeoutMs / 2);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QCOMPARE(messages.count(), 1);
	QVERIFY(messages.first().contains(QStringLiteral("changed as a whole")));
	QVERIFY(messages.first().endsWith(QStringLiteral(": E")));
}


void CCompositeLockTest::testDestroy_LockInUseIsReported()
{
	TakeCriticalMessages();
	QtMessageHandler previousHandler = qInstallMessageHandler(CollectingMessageHandler);

	{
		icomp::CCompositeLock unusedLock;
		icomp::CCompositeLock::CLocker locker(unusedLock);
	}

	const QStringList unusedMessages = TakeCriticalMessages();

	{
		icomp::CCompositeLock ownedLock;
		ownedLock.Lock();
	}

	const QStringList ownedMessages = TakeCriticalMessages();

	qInstallMessageHandler(previousHandler);

	QVERIFY(unusedMessages.isEmpty());
	QCOMPARE(ownedMessages.count(), 1);
	QVERIFY(ownedMessages.first().contains(QStringLiteral("destroyed while a thread owns it")));
}


void CCompositeLockTest::testDestroy_NextOwnerCanDestroyTheReleasedLock()
{
	// The thread that takes the lock after another one can destroy it at once, as ~CCompositeComponent() does:
	// the thread that has released the lock must not use it any more, even if it has not returned from Unlock() yet.
	// The memory of the destroyed lock is filled with a pattern that is neither a valid state nor valid pointers:
	// an Unlock() that reads the lock after the release takes a waiting thread for granted and crashes.
	constexpr int roundCount = 300000;

	alignas(icomp::CCompositeLock) unsigned char storage[sizeof(icomp::CCompositeLock)];
	icomp::CCompositeLock* lockPtr = nullptr;

	std::atomic<int> ownedRound(0);
	std::atomic<int> releasedRound(0);
	std::atomic<int> createdRound(0);

	std::thread releasingThread([&](){
		for (int round = 1; round <= roundCount; ++round){
			while (createdRound.load() < round){
				std::this_thread::yield();
			}

			lockPtr->Lock();
			ownedRound.store(round);
			lockPtr->Unlock();

			releasedRound.store(round);
		}
	});

	int changedCount = 0;
	for (int round = 1; round <= roundCount; ++round){
		lockPtr = new (storage) icomp::CCompositeLock;
		createdRound.store(round);

		while (ownedRound.load() < round){
			std::this_thread::yield();
		}

		if ((round % 2) == 0){
			lockPtr->Lock();
		}
		else{
			while (!lockPtr->TryLockFor(0)){
			}
		}

		lockPtr->Unlock();
		lockPtr->~CCompositeLock();
		std::memset(storage, 0x5a, sizeof(storage));

		while (releasedRound.load() < round){
			std::this_thread::yield();
		}

		for (unsigned char value : storage){
			if (value != 0x5a){
				++changedCount;

				break;
			}
		}
	}

	releasingThread.join();

	QCOMPARE(changedCount, 0);
}


void CCompositeLockTest::testCircle_AnotherBranchAllowsHandover()
{
	// A owns X and P and needs Y. B enters X above A, releases Y and then needs Y again.
	// The test thread takes Y in between and needs P. Its direct circle with A is blocked
	// by the creation of 'p' and A's suspension. Only the longer circle lets B enter Y.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockP;
	icomp::CCompositeLock lockY;
	QSemaphore ownsX;
	QSemaphore ownsY;
	QSemaphore releasedY;
	QSemaphore retakenY;
	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	std::thread owner([&](){
		icomp::CCompositeLock::CLocker x(lockX);
		icomp::CCompositeLock::CLocker p(lockP);
		icomp::CCompositeLock::CCreationScope creation(lockP, "p");
		ownsX.release();
		ownsY.acquire();

		icomp::CCompositeLock::CLocker y(lockY, "d");
	});

	std::thread borrower([&](){
		bool entered;
		{
			icomp::CCompositeLock::CLocker y(lockY);
			icomp::CCompositeLock::CCreationScope creation(lockY, "d");
			ownsY.release();
			ownsX.acquire();
			entered = lockX.TryLockFor(s_longTimeoutMs, "x");
		}
		releasedY.release();
		retakenY.acquire();

		if (entered){
			lockY.Lock("c");
			lockY.Unlock();
			lockX.Unlock();
		}
	});

	releasedY.acquire();
	lockY.Lock();
	retakenY.release();

	const bool bothWaiting = CCompositeLockTestAccess::WaitForWaiters(lockY, 2);
	const bool entered = bothWaiting && lockP.TryLockFor(s_longTimeoutMs, "p");
	if (entered){
		lockP.Unlock();
	}
	lockY.Unlock();

	borrower.join();
	owner.join();

	QVERIFY(bothWaiting);
	QVERIFY(entered);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 3);
}


void CCompositeLockTest::testLock_WaitingThreadsAreWokenOneAfterAnother()
{
	// Only the thread that has waited longest is woken, and it has to wake the next one
	const int threadsCount = 5;

	icomp::CCompositeLock lock;
	std::atomic<int> gotLock(0);
	QList<int> order;
	bool areWaiting = true;

	lock.Lock();

	std::vector<std::thread> threads;
	for (int i = 0; i < threadsCount; ++i){
		threads.emplace_back([&, i](){
			// Some of the threads can give up, but none of them does
			if (lock.TryLockFor((i % 2 == 0) ? -1 : s_longTimeoutMs)){
				++gotLock;
				order.append(i);

				lock.Unlock();
			}
		});

		areWaiting = areWaiting && icomp::CCompositeLockTestAccess::WaitForWaiters(lock, i + 1);
	}

	lock.Unlock();

	for (std::thread& thread : threads){
		thread.join();
	}

	QVERIFY(areWaiting);
	QCOMPARE(gotLock.load(), threadsCount);

	// A thread sleeps for sure when the next one is counted. The last one can still be about to try the lock again
	order.removeOne(threadsCount - 1);
	QCOMPARE(order, QList<int>() << 0 << 1 << 2 << 3);
}


void CCompositeLockTest::testLock_SuspendedOwnerIsNotWokenInsteadOfAnotherThread()
{
	// The owner of X waits for Y first, another thread waits for Y after it. The test thread owns Y and is let in to X
	// above the owner. When it releases Y, the owner has waited longest, but it must not continue before the test thread
	// has left X: the other thread has to be woken.
	icomp::CCompositeLock lockX;
	icomp::CCompositeLock lockY;
	QSemaphore ownsX;
	QSemaphore otherGotY;
	bool ownerGotY = false;

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	lockY.Lock();

	std::thread owner([&](){
		icomp::CCompositeLock::CLocker x(lockX);
		ownsX.release();

		icomp::CCompositeLock::CLocker y(lockY);
		ownerGotY = true;
	});

	ownsX.acquire();
	const bool isOwnerWaiting = icomp::CCompositeLockTestAccess::WaitForWaiters(lockY, 1);

	std::thread other([&](){
		icomp::CCompositeLock::CLocker y(lockY);
		otherGotY.release();
	});

	const bool areBothWaiting = icomp::CCompositeLockTestAccess::WaitForWaiters(lockY, 2);

	const bool isLetIn = lockX.TryLockFor(s_longTimeoutMs, "x");
	lockY.Unlock();

	const bool isOtherWoken = otherGotY.tryAcquire(1, s_longTimeoutMs);

	if (isLetIn){
		lockX.Unlock();
	}

	owner.join();
	other.join();

	QVERIFY(isOwnerWaiting);
	QVERIFY(areBothWaiting);
	QVERIFY(isLetIn);
	QVERIFY(isOtherWoken);
	QVERIFY(ownerGotY);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


I_ADD_TEST(CCompositeLockTest);


