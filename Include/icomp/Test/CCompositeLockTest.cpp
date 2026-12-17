// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/Test/CCompositeLockTest.h>


// STL includes
#include <atomic>
#include <memory>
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

	QElapsedTimer timer;
	timer.start();
	QVERIFY(!lock.TryLockFor(200));
	QVERIFY(timer.elapsed() >= 150);

	isReleased.release();
	owner.join();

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

	QTest::qWait(100);
	QVERIFY(!isTaken);

	lock.Unlock();
	waiter.join();

	QVERIFY(isTaken);
}


int CCompositeLockTest::RunTwoLocksCircle(bool isFirstThreadWaitingFirst, int timeoutMs, QString& order)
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
				QThread::msleep(300);
			}

			if (lockY.TryLockFor(timeoutMs, "D")){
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
				QThread::msleep(300);
			}

			if (lockX.TryLockFor(timeoutMs, "E")){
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


I_ADD_TEST(CCompositeLockTest);


