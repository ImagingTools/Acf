// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>


/**
	The lock of a composite component: mutual exclusion, and the hand-over that ends the wait of the threads
	which wait in a circle for the locks of each other.
*/
class CCompositeLockTest: public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void cleanup();

	void testRegistry_ConcurrentFirstUseSharesOneRegistry();
	void testLock_IsRecursive();
	void testLock_ExcludesThreads();
	void testLock_TimesOutWhileAnotherThreadOwnsIt();
	void testLock_ReleasedLockIsTakenByAWaitingThread();
	void testLock_WaitingThreadsAreWokenOneAfterAnother();
	void testLock_SuspendedOwnerIsNotWokenInsteadOfAnotherThread();
	void testCircle_TwoLocksAreResolvedWhenTheFirstThreadWaitsFirst();
	void testCircle_TwoLocksAreResolvedWhenTheSecondThreadWaitsFirst();
	void testCircle_ThreeLocksAreResolved();
	void testCircle_RealCircularDependencyIsNotResolved();
	void testCircle_DisabledHandoverKeepsTheWait();
	void testCircle_EnteredThreadFinishesBeforeTheOwnerContinues();
	void testNoCircle_ManyThreadsNeverHandOver();
	void testNested_ComponentOfTheSuspendedOwnerIsNotGivenOut();
	void testMessages_AreWrittenWithoutTheRegistryMutex();
	void testTimeout_SuspendedOwnerWaitsUntilTheEnteredThreadLeaves();
	void testChain_SuspendedOwnerWaitsWhenItsLockIsReleasedByATimeout();
	void testCircle_RestoredOwnerIsLetInAgain();
	void testCircle_SuspendedOwnerDoesNotTakeItsLockBeforeItContinues();
	void testCircle_EnablingHandoverResolvesTheWaitingCircle();
	void testMessages_HandoverWarningIsWrittenAfterLeaving();
	void testFastPath_ManyThreadsWithOwnLocks();
	void testExclusive_OwnerInExclusiveScopeIsNotEntered();
	void testExclusive_ThreadWithoutComponentIdIsNotLetIn();
	void testExclusive_EnteredThreadIsReportedWhenItChangesTheComposite();
	void testDestroy_LockInUseIsReported();
	void testDestroy_NextOwnerCanDestroyTheReleasedLock();
	void testCircle_AnotherBranchAllowsHandover();

private:
	/**
		The circle of two locks as in a server start: the first thread owns the lock X and creates 'E' in it,
		the second thread owns Y and creates 'C' in it. The first one needs 'D' of Y, the second one needs 'E' of X.
		\param	isFirstThreadWaitingFirst	true, if the second thread closes the circle.
		\param	firstTimeoutMs				timeout of the first thread, the second one waits long enough to get X after it.
		\return	number of the threads that got the lock they waited for.
	*/
	int RunTwoLocksCircle(bool isFirstThreadWaitingFirst, int firstTimeoutMs, QString& order);
};


