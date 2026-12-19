// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/CCompositeLock.h>


// STL includes
#include <utility>

// Qt includes
#include <QtCore/QAtomicInt>
#include <QtCore/QDebug>
#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>


namespace icomp
{


// Registry of the waiting threads and the guard of the state that the waiting threads share

struct CCompositeLock::Registry
{
	Registry()
		:isHandoverEnabled((qEnvironmentVariableIsSet("ACF_COMPOSITE_LOCK_HANDOVER") && (qEnvironmentVariableIntValue("ACF_COMPOSITE_LOCK_HANDOVER") == 0)) ? 0 : 1)
	{
	}

	QMutex mutex;

	/**
		Thread -> what it waits for.
	*/
	QHash<Qt::HANDLE, WaitInfo*> waiting;

	/**
		Thread -> the locks where it is a suspended owner.
	*/
	QHash<Qt::HANDLE, QList<CCompositeLock*>> suspendedIn;

	/**
		Woken when a thread leaves a lock above a suspended owner.
	*/
	QWaitCondition suspendedCondition;

	QAtomicInt handoverCount;
	QAtomicInt isHandoverEnabled;
};


// public methods of the embedded class CLocker

CCompositeLock::CLocker::CLocker(CCompositeLock& lock, const QByteArray& wantedId)
	:m_lock(lock)
{
	m_lock.Lock(wantedId);
}


CCompositeLock::CLocker::~CLocker()
{
	m_lock.Unlock();
}


// public methods of the embedded class CCreationScope

CCompositeLock::CCreationScope::CCreationScope(CCompositeLock& lock, const QByteArray& componentId)
	:m_lock(lock)
{
	m_lock.BeginCreation(componentId);
}


CCompositeLock::CCreationScope::~CCreationScope()
{
	m_lock.EndCreation();
}


// public methods

void CCompositeLock::Lock(const QByteArray& wantedId)
{
	if (!TryLockFast(QThread::currentThreadId())){
		LockInternal(wantedId, -1);
	}
}


bool CCompositeLock::TryLockFor(int timeoutMs, const QByteArray& wantedId)
{
	if (TryLockFast(QThread::currentThreadId())){
		return true;
	}

	return LockInternal(wantedId, timeoutMs);
}


void CCompositeLock::Unlock()
{
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());
	Q_ASSERT(m_depth > 0);

	if (--m_depth > 0){
		return;
	}

	Q_ASSERT(m_creating.isEmpty());

	if (!m_isHandover){
		// Sequentially consistent with the increment of m_waitingCount in LockInternal():
		// either the waiting thread sees the free lock, or this thread sees the waiting one and wakes it
		m_owner.store(nullptr);

		if (m_waitingCount.load() > 0){
			QMutexLocker locker(&GetRegistry().mutex);

			m_condition.wakeAll();
		}

		return;
	}

	// The thread entered the lock above a suspended owner, which continues now
	Registry& registry = GetRegistry();

	QMutexLocker locker(&registry.mutex);

	Q_ASSERT(!m_suspended.isEmpty());

	Frame frame = m_suspended.takeLast();

	m_depth = frame.depth;
	m_creating = std::move(frame.creating);
	m_isHandover = frame.isHandover;
	m_owner.store(frame.owner);

	auto suspendedIter = registry.suspendedIn.find(frame.owner);
	Q_ASSERT(suspendedIter != registry.suspendedIn.end());
	if (suspendedIter != registry.suspendedIn.end()){
		suspendedIter->removeOne(this);
		if (suspendedIter->isEmpty()){
			registry.suspendedIn.erase(suspendedIter);
		}
	}

	registry.suspendedCondition.wakeAll();
	m_condition.wakeAll();
}


bool CCompositeLock::IsCreatedBySuspendedOwner(const QByteArray& componentId) const
{
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());

	// Only a thread that entered the lock above a suspended owner has suspended owners below it
	if (!m_isHandover || componentId.isEmpty()){
		return false;
	}

	QMutexLocker locker(&GetRegistry().mutex);

	for (const Frame& frame : m_suspended){
		if (frame.creating.contains(componentId)){
			return true;
		}
	}

	return false;
}


int CCompositeLock::GetHandoverCount()
{
	return GetRegistry().handoverCount.loadRelaxed();
}


void CCompositeLock::SetHandoverEnabled(bool isEnabled)
{
	GetRegistry().isHandoverEnabled.storeRelaxed(isEnabled ? 1 : 0);
}


// private methods

CCompositeLock::Registry& CCompositeLock::GetRegistry()
{
	// It is never destroyed: a composite can be destroyed after the static objects of the process
	static Registry* registryPtr = new Registry;

	return *registryPtr;
}


bool CCompositeLock::TryLockFast(Qt::HANDLE threadId)
{
	// Only this thread can set or clear itself as the owner, so the relaxed load is exact for this comparison
	if (m_owner.load(std::memory_order_relaxed) == threadId){
		++m_depth;

		return true;
	}

	Qt::HANDLE expectedOwner = nullptr;
	if (m_owner.compare_exchange_strong(expectedOwner, threadId)){
		Q_ASSERT(m_depth == 0 && m_creating.isEmpty() && !m_isHandover);

		m_depth = 1;

		return true;
	}

	return false;
}


bool CCompositeLock::LockInternal(const QByteArray& wantedId, int timeoutMs)
{
	Registry& registry = GetRegistry();
	const Qt::HANDLE threadId = QThread::currentThreadId();

	QMutexLocker locker(&registry.mutex);

	QList<QByteArray> messages;

	// Writes the messages without the registry mutex, the message handler can use the composites
	auto writeMessages = [&locker, &messages](){
		if (messages.isEmpty()){
			return false;
		}

		QList<QByteArray> pendingMessages;
		pendingMessages.swap(messages);

		locker.unlock();

		for (const QByteArray& message : std::as_const(pendingMessages)){
			qCritical("%s", message.constData());
		}

		locker.relock();

		return true;
	};

	WaitInfo info;
	info.lockPtr = this;
	info.wantedId = wantedId;
	registry.waiting.insert(threadId, &info);

	m_waitingCount.fetch_add(1);

	QElapsedTimer timer;
	timer.start();

	bool retVal = true;
	for (;;){
		if (info.isGranted || TryLockFast(threadId)){
			break;
		}

		ResolveDeadlock(registry, threadId, messages);
		if (info.isGranted){
			break;
		}

		if (writeMessages()){
			// The state could change while the mutex was released
			continue;
		}

		if (timeoutMs < 0){
			m_condition.wait(&registry.mutex);

			continue;
		}

		const qint64 timeLeft = timeoutMs - timer.elapsed();
		if (timeLeft <= 0){
			retVal = false;

			break;
		}

		m_condition.wait(&registry.mutex, static_cast<unsigned long>(timeLeft));
	}

	m_waitingCount.fetch_sub(1);

	// A suspended owner must not continue before the threads that entered its locks above it have left them,
	// although the lock it waited for has been released or its wait has timed out
	info.lockPtr = nullptr;
	info.isGranted = false;
	while (registry.suspendedIn.contains(threadId)){
		ResolveDeadlock(registry, threadId, messages);
		if (writeMessages()){
			continue;
		}

		registry.suspendedCondition.wait(&registry.mutex);
	}

	Q_ASSERT(messages.isEmpty());

	registry.waiting.remove(threadId);

	const QByteArray handoverMessage = info.handoverMessage;

	locker.unlock();

	if (!handoverMessage.isEmpty()){
		qWarning("%s", handoverMessage.constData());
	}

	return retVal;
}


bool CCompositeLock::IsCreating(const QByteArray& componentId) const
{
	if (componentId.isEmpty()){
		return false;
	}

	if (m_creating.contains(componentId)){
		return true;
	}

	for (const Frame& frame : m_suspended){
		if (frame.creating.contains(componentId)){
			return true;
		}
	}

	return false;
}


QList<Qt::HANDLE> CCompositeLock::GetBlockers(const Registry& registry, Qt::HANDLE threadId, const WaitInfo& info)
{
	QList<Qt::HANDLE> retVal;

	if (info.lockPtr != nullptr){
		const Qt::HANDLE ownerId = info.lockPtr->m_owner.load();
		if ((ownerId != nullptr) && (ownerId != threadId)){
			retVal.append(ownerId);
		}
	}

	const auto suspendedIter = registry.suspendedIn.constFind(threadId);
	if (suspendedIter != registry.suspendedIn.cend()){
		for (const CCompositeLock* lockPtr : *suspendedIter){
			const Qt::HANDLE ownerId = lockPtr->m_owner.load();
			if ((ownerId != nullptr) && (ownerId != threadId)){
				retVal.append(ownerId);
			}
		}
	}

	return retVal;
}


bool CCompositeLock::FindCircle(
			const Registry& registry,
			Qt::HANDLE startId,
			Qt::HANDLE threadId,
			QList<Qt::HANDLE>& path,
			QSet<Qt::HANDLE>& visited)
{
	const WaitInfo* infoPtr = registry.waiting.value(threadId);
	if ((infoPtr == nullptr) || infoPtr->isGranted){
		// The thread runs
		return false;
	}

	path.append(threadId);
	visited.insert(threadId);

	const QList<Qt::HANDLE> blockers = GetBlockers(registry, threadId, *infoPtr);
	for (Qt::HANDLE blockerId : blockers){
		if (blockerId == startId){
			return true;
		}

		if (!visited.contains(blockerId) && FindCircle(registry, startId, blockerId, path, visited)){
			return true;
		}
	}

	path.removeLast();

	return false;
}


void CCompositeLock::ResolveDeadlock(Registry& registry, Qt::HANDLE threadId, QList<QByteArray>& messages)
{
	if (registry.isHandoverEnabled.loadRelaxed() == 0){
		return;
	}

	// The circle of the threads: each of them waits until the next one leaves a lock
	QList<Qt::HANDLE> circle;
	QSet<Qt::HANDLE> visited;
	if (!FindCircle(registry, threadId, threadId, circle, visited)){
		return;
	}

	for (Qt::HANDLE candidateId : std::as_const(circle)){
		WaitInfo& info = *registry.waiting.value(candidateId);

		// A thread that only waits to stop being a suspended owner has nothing to enter,
		// and a suspended owner must not continue before the threads above it have left
		if ((info.lockPtr == nullptr) || registry.suspendedIn.contains(candidateId)){
			continue;
		}

		CCompositeLock& lock = *info.lockPtr;
		const Qt::HANDLE ownerId = lock.m_owner.load();
		if (ownerId == nullptr){
			continue;
		}

		// The component that is being created by a suspended owner must not be given out before it is finished
		if (lock.IsCreating(info.wantedId)){
			continue;
		}

		QByteArray suspendedIds;
		for (const Frame& frame : std::as_const(lock.m_suspended)){
			for (const QByteArray& id : frame.creating){
				suspendedIds += suspendedIds.isEmpty() ? id : (", " + id);
			}
		}
		for (const QByteArray& id : std::as_const(lock.m_creating)){
			suspendedIds += suspendedIds.isEmpty() ? id : (", " + id);
		}

		const QByteArray wantedText = info.wantedId.isEmpty() ? QByteArray("a component") : ("'" + info.wantedId + "'");
		info.handoverMessage = "Components creation: the thread that needs " + wantedText + " enters a composite whose owner "
					"waits for a lock held by this thread, the components being created by the owner: " + suspendedIds;

		// The owner is suspended, it waits in LockInternal() and does not touch its state
		Frame frame;
		frame.owner = ownerId;
		frame.depth = lock.m_depth;
		frame.creating = std::move(lock.m_creating);
		frame.isHandover = lock.m_isHandover;
		lock.m_suspended.append(std::move(frame));

		lock.m_creating.clear();
		lock.m_depth = 1;
		lock.m_isHandover = true;
		lock.m_owner.store(candidateId);

		registry.suspendedIn[ownerId].append(&lock);

		info.isGranted = true;

		lock.m_condition.wakeAll();

		registry.handoverCount.ref();

		return;
	}

	// No thread of the circle can be let in: each of them needs a component being created by the thread it waits for,
	// or is a suspended owner itself
	for (Qt::HANDLE circleId : std::as_const(circle)){
		if (registry.waiting.value(circleId)->isReported){
			return;
		}
	}

	for (Qt::HANDLE circleId : std::as_const(circle)){
		WaitInfo& info = *registry.waiting.value(circleId);
		info.isReported = true;

		if (info.lockPtr != nullptr){
			const QByteArray wantedText = info.wantedId.isEmpty() ? QByteArray("a component") : ("'" + info.wantedId + "'");
			messages.append("Components creation: the components wait for each other (circular dependency), the thread needs " + wantedText +
						" of a composite, which cannot be given out before a thread that waits for this thread continues");
		}
	}
}


void CCompositeLock::BeginCreation(const QByteArray& componentId)
{
	// Only the owner changes the list. Other threads read it under the registry mutex only while the owner waits,
	// and the owner has locked the registry mutex after the change before it started to wait
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());

	m_creating.append(componentId);
}


void CCompositeLock::EndCreation()
{
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());
	Q_ASSERT(!m_creating.isEmpty());

	m_creating.removeLast();
}


} // namespace icomp


