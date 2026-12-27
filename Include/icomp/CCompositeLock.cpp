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

#if defined(_MSC_VER)
#include <intrin.h>
#endif


namespace icomp
{


namespace
{


/**
	Tells the processor that the thread waits actively.
*/
inline void PauseProcessor()
{
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
	_mm_pause();
#elif defined(_MSC_VER) && (defined(_M_ARM) || defined(_M_ARM64))
	__yield();
#elif defined(__i386__) || defined(__x86_64__)
	__builtin_ia32_pause();
#elif defined(__arm__) || defined(__aarch64__)
	__asm__ __volatile__("yield");
#endif
}


} // namespace


// Registry of the waiting threads and the guard of the state that the waiting threads share

struct CCompositeLock::Registry
{
	Registry()
		:isHandoverEnabled(IsHandoverDisabledByEnvironment() ? 0 : 1),
		// With a single processor the owner cannot release the lock while this thread tries to get it
		spinCount((QThread::idealThreadCount() > 1) ? s_spinCount : 0)
	{
	}

	/**
		Only a value that is a valid integer 0 turns the hand-over off.
	*/
	static bool IsHandoverDisabledByEnvironment()
	{
		bool isValid = false;
		const int value = qEnvironmentVariableIntValue("ACF_COMPOSITE_LOCK_HANDOVER", &isValid);

		return isValid && (value == 0);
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

	/**
		Counter of the threads in LockInternal() that wait for the locks with the given hash of the address.
		A thread that has released a lock can read it, but not a member of the lock: the lock can already be destroyed.
		The thread locks the mutex only if the counter of its lock is not zero, the waiting threads of the other locks
		are rarely counted there too.
	*/
	std::atomic<int>& GetWaitingCount(const CCompositeLock* lockPtr)
	{
		// The upper bits of the product depend on all bits of the address (Fibonacci hashing)
		const quint64 hash = quint64(reinterpret_cast<quintptr>(lockPtr)) * Q_UINT64_C(0x9E3779B97F4A7C15);

		return waitingCounts[hash >> (64 - s_waitingCountsBits)];
	}

	static constexpr int s_waitingCountsBits = 6;

	std::atomic<int> waitingCounts[1 << s_waitingCountsBits] = {};

	QAtomicInt handoverCount;
	QAtomicInt isHandoverEnabled;

	/**
		Number of the attempts of \c TryLockSpinning(), 0 with a single processor.
		Putting a thread to sleep and waking it takes about as long as all attempts together, some ten microseconds.
	*/
	const int spinCount;

	static constexpr int s_spinCount = 24;
	static constexpr int s_maxPauseCount = 32;

	/**
		Number of the next waiting thread.
	*/
	quint64 nextWaitNumber = 0;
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


// public methods of the embedded class CExclusiveScope

CCompositeLock::CExclusiveScope::CExclusiveScope(CCompositeLock& lock)
	:m_lock(lock)
{
	m_lock.BeginExclusive();
}


CCompositeLock::CExclusiveScope::~CExclusiveScope()
{
	m_lock.EndExclusive();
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

CCompositeLock::CCompositeLock()
	// This code is linked into the binary that constructs the lock, so the lock uses the registry of that binary
	:m_registryPtr(&GetRegistry())
{
}


CCompositeLock::~CCompositeLock()
{
	// A waiting thread keeps the address of the lock in the registry, where the circle search of any thread reads it.
	// Destroying a lock in use was already undefined with a mutex, here it can also break unrelated threads
	if ((m_owner.load() != nullptr) || (m_waitingCount.load() > 0)){
		qCritical("Components creation: the lock of a composite is destroyed while a thread owns it or waits for it");
	}
}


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
	Q_ASSERT(m_exclusiveDepth == 0);

	// The registry of the lock, not of the binary that runs this code: the waiting threads wait with its mutex.
	// It is never destroyed
	Registry& registry = *m_registryPtr;

	if (!m_isHandover){
		// Only the address of the lock is used, the counter is in the registry
		std::atomic<int>& waitingCount = registry.GetWaitingCount(this);

		// Sequentially consistent with the increment of the counter in LockInternal():
		// either the waiting thread sees the free lock, or this thread sees the waiting one and wakes it
		m_owner.store(nullptr);

		// The next owner can destroy the lock from here on, e.g. ~CCompositeComponent() takes the lock to wait for the other
		// threads. The members are used only if a thread waits for the lock: it cannot be destroyed then,
		// and the waiting thread does not continue while the registry mutex is locked
		if (waitingCount.load() > 0){
			QMutexLocker locker(&registry.mutex);

			WakeNextThread(registry, this);
		}

		return;
	}

	// The thread entered the lock above a suspended owner, which continues now
	QMutexLocker locker(&registry.mutex);

	Q_ASSERT(!m_suspended.isEmpty());

	Frame frame = m_suspended.takeLast();

	m_depth = frame.depth;
	m_exclusiveDepth = frame.exclusiveDepth;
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
	WakeAllThreads(registry, this);

	// The restored owner can take the lock it waits for, or be let in elsewhere again: a circle through that lock
	// could not be resolved while it was suspended, so it has to be checked again
	const WaitInfo* ownerInfoPtr = registry.waiting.value(frame.owner);
	if ((ownerInfoPtr != nullptr) && (ownerInfoPtr->lockPtr != nullptr) && (ownerInfoPtr->lockPtr != this)){
		WakeAllThreads(registry, ownerInfoPtr->lockPtr);
	}

	locker.unlock();

	// Written after this thread has left the lock: the message handler could need a lock of the restored owner
	if (!frame.handoverMessage.isEmpty()){
		qWarning("%s", frame.handoverMessage.constData());
	}
}


bool CCompositeLock::IsCreatedBySuspendedOwner(const QByteArray& componentId) const
{
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());

	// Only a thread that entered the lock above a suspended owner has suspended owners below it
	if (!m_isHandover || componentId.isEmpty()){
		return false;
	}

	QMutexLocker locker(&m_registryPtr->mutex);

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
	Registry& registry = GetRegistry();

	QMutexLocker locker(&registry.mutex);

	registry.isHandoverEnabled.storeRelaxed(isEnabled ? 1 : 0);

	if (isEnabled){
		// The threads that already wait in a circle check it again
		for (WaitInfo* infoPtr : std::as_const(registry.waiting)){
			infoPtr->condition.wakeAll();
		}

		registry.suspendedCondition.wakeAll();
	}
}


// private methods

std::atomic<CCompositeLock::Registry*> CCompositeLock::s_registryPtr{nullptr};


CCompositeLock::Registry& CCompositeLock::GetRegistry()
{
	Registry* registryPtr = s_registryPtr.load(std::memory_order_acquire);
	if (registryPtr == nullptr){
		// Several threads can get here at the same time, only the first published registry is used.
		// It is never destroyed: a composite can be destroyed after the static objects of the process.
		Registry* newRegistryPtr = new Registry;
		if (s_registryPtr.compare_exchange_strong(registryPtr, newRegistryPtr, std::memory_order_acq_rel, std::memory_order_acquire)){
			registryPtr = newRegistryPtr;
		}
		else{
			delete newRegistryPtr;
		}
	}

	return *registryPtr;
}


bool CCompositeLock::TryLockFast(Qt::HANDLE threadId)
{
	// Another thread can make this thread the owner (a suspended owner is restored while it writes messages
	// in LockInternal() without the registry mutex): the acquire load sees the owner state written before
	if (m_owner.load(std::memory_order_acquire) == threadId){
		++m_depth;

		return true;
	}

	Qt::HANDLE expectedOwner = nullptr;
	if (m_owner.compare_exchange_strong(expectedOwner, threadId)){
		Q_ASSERT(m_depth == 0 && m_exclusiveDepth == 0 && m_creating.isEmpty() && !m_isHandover);

		m_depth = 1;

		return true;
	}

	return false;
}


bool CCompositeLock::TryLockSpinning(Qt::HANDLE threadId)
{
	const int spinCount = m_registryPtr->spinCount;
	int pauseCount = 1;
	for (int i = 0; i < spinCount; ++i){
		// The pauses get longer: each access of a waiting thread to the lock slows its owner down
		for (int j = 0; j < pauseCount; ++j){
			PauseProcessor();
		}
		pauseCount = qMin(2 * pauseCount, Registry::s_maxPauseCount);

		// Reading the owner first costs the owner less than trying to change it
		if ((m_owner.load(std::memory_order_relaxed) == nullptr) && TryLockFast(threadId)){
			return true;
		}
	}

	return false;
}


bool CCompositeLock::LockInternal(const QByteArray& wantedId, int timeoutMs)
{
	// The waiting threads of this lock are only in the registry of the lock, so they are woken by any binary,
	// and the locks of the circles found there are all locks of this registry
	Registry& registry = *m_registryPtr;
	const Qt::HANDLE threadId = QThread::currentThreadId();

	// The thread is not registered as a waiting one yet, so it cannot be a suspended owner and may take the lock
	if (TryLockSpinning(threadId)){
		return true;
	}

	QMutexLocker locker(&registry.mutex);

	QList<QByteArray> messages;

	WaitInfo info;
	info.lockPtr = this;
	info.wantedId = wantedId;
	info.waitNumber = registry.nextWaitNumber++;

	// A message handler that uses a composite can call this method while the outer call of the thread writes messages.
	// The wait of the outer call is restored at the end.
	WaitInfo* outerInfoPtr = registry.waiting.take(threadId);

	registry.waiting.insert(threadId, &info);

	// Writes the messages without the registry mutex, the message handler can use the composites.
	// Meanwhile the thread runs code, so it is not a waiting thread: no circle goes through it and it is not let in anywhere.
	auto writeMessages = [&locker, &messages, &registry, &info, threadId](){
		if (messages.isEmpty()){
			return false;
		}

		QList<QByteArray> pendingMessages;
		pendingMessages.swap(messages);

		registry.waiting.remove(threadId);

		locker.unlock();

		for (const QByteArray& message : std::as_const(pendingMessages)){
			qCritical("%s", message.constData());
		}

		locker.relock();

		registry.waiting.insert(threadId, &info);

		return true;
	};

	std::atomic<int>& waitingCount = registry.GetWaitingCount(this);

	m_waitingCount.fetch_add(1);
	waitingCount.fetch_add(1);

	QElapsedTimer timer;
	timer.start();

	bool retVal = true;
	for (;;){
		if (info.isGranted){
			break;
		}

		// A suspended owner does not take the lock before it continues: the thread that entered its lock above it
		// could need this lock again. When the owner is restored, this lock is woken.
		if (!registry.suspendedIn.contains(threadId) && TryLockFast(threadId)){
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
			info.condition.wait(&registry.mutex);

			continue;
		}

		const qint64 timeLeft = timeoutMs - timer.elapsed();
		if (timeLeft <= 0){
			retVal = false;

			break;
		}

		info.condition.wait(&registry.mutex, static_cast<unsigned long>(timeLeft));
	}

	waitingCount.fetch_sub(1);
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
	if (outerInfoPtr != nullptr){
		registry.waiting.insert(threadId, outerInfoPtr);
	}

	locker.unlock();

	return retVal;
}


void CCompositeLock::WakeNextThread(const Registry& registry, const CCompositeLock* lockPtr)
{
	// A thread that does not take the lock must not be woken instead of another one: a suspended owner waits until
	// it is restored, and the restoring thread wakes it then. If any thread is faster than the woken one, it wakes
	// the next thread when it releases the lock. A thread that gives up because of its timeout has tried to take
	// the lock before, with the registry mutex locked, so it does not lose the wake-up
	WaitInfo* nextInfoPtr = nullptr;
	for (auto iter = registry.waiting.cbegin(); iter != registry.waiting.cend(); ++iter){
		WaitInfo* infoPtr = iter.value();
		if (		(infoPtr->lockPtr == lockPtr) &&
					((nextInfoPtr == nullptr) || (infoPtr->waitNumber < nextInfoPtr->waitNumber)) &&
					!registry.suspendedIn.contains(iter.key())){
			nextInfoPtr = infoPtr;
		}
	}

	if (nextInfoPtr != nullptr){
		nextInfoPtr->condition.wakeAll();
	}
}


void CCompositeLock::WakeAllThreads(const Registry& registry, const CCompositeLock* lockPtr)
{
	for (WaitInfo* infoPtr : std::as_const(registry.waiting)){
		if (infoPtr->lockPtr == lockPtr){
			infoPtr->condition.wakeAll();
		}
	}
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


bool CCompositeLock::IsExclusive() const
{
	if (m_exclusiveDepth > 0){
		return true;
	}

	for (const Frame& frame : m_suspended){
		if (frame.exclusiveDepth > 0){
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


QList<Qt::HANDLE> CCompositeLock::FindCycleMembers(const Registry& registry, Qt::HANDLE startId)
{
	// A suspended thread can wait both for its requested lock and for the threads above it.
	// The first circle found may have no eligible request, while another one can make progress.
	// Record the reverse edges of the reachable wait graph, visiting each thread only once.
	QHash<Qt::HANDLE, QList<Qt::HANDLE>> waiters;
	QList<Qt::HANDLE> reachable;
	reachable.append(startId);
	for (int i = 0; i < reachable.size(); ++i){
		const Qt::HANDLE threadId = reachable.at(i);
		const WaitInfo* infoPtr = registry.waiting.value(threadId);
		if ((infoPtr == nullptr) || infoPtr->isGranted){
			continue;
		}

		const QList<Qt::HANDLE> blockers = GetBlockers(registry, threadId, *infoPtr);
		for (Qt::HANDLE blockerId : blockers){
			if ((blockerId != startId) && !waiters.contains(blockerId)){
				reachable.append(blockerId);
			}
			waiters[blockerId].append(threadId);
		}
	}

	if (!waiters.contains(startId)){
		return {};
	}

	// Follow the reverse edges back from startId. Only threads in its strongly connected
	// component can participate in a hand-over. A running owner has no outgoing wait edge.
	QSet<Qt::HANDLE> members;
	QList<Qt::HANDLE> pending;
	pending.append(startId);
	members.insert(startId);
	while (!pending.isEmpty()){
		const QList<Qt::HANDLE> predecessors = waiters.take(pending.takeLast());
		for (Qt::HANDLE predecessor : predecessors){
			if (!members.contains(predecessor)){
				members.insert(predecessor);
				pending.append(predecessor);
			}
		}
	}

	// Keep the requesting thread first, then its blockers in wait order.
	QList<Qt::HANDLE> result;
	for (Qt::HANDLE threadId : std::as_const(reachable)){
		if (members.contains(threadId)){
			result.append(threadId);
		}
	}

	return result;
}


void CCompositeLock::ResolveDeadlock(Registry& registry, Qt::HANDLE threadId, QList<QByteArray>& messages)
{
	if (registry.isHandoverEnabled.loadRelaxed() == 0){
		return;
	}

	if (registry.waiting.size() < 2){
		return;
	}

	const QList<Qt::HANDLE> circle = FindCycleMembers(registry, threadId);
	for (Qt::HANDLE candidateId : std::as_const(circle)){
		WaitInfo& info = *registry.waiting.value(candidateId);

		// A thread that only waits to stop being a suspended owner has nothing to enter,
		// and a suspended owner must not continue before the threads above it have left
		if ((info.lockPtr == nullptr) || registry.suspendedIn.contains(candidateId)){
			continue;
		}

		// Only the access to a named subcomponent can be done above a suspended owner
		if (info.wantedId.isEmpty()){
			continue;
		}

		CCompositeLock& lock = *info.lockPtr;
		const Qt::HANDLE ownerId = lock.m_owner.load();
		if (ownerId == nullptr){
			continue;
		}

		// The component that is being created by a suspended owner must not be given out before it is finished,
		// and nobody enters while an owner changes the composite as a whole
		if (lock.IsCreating(info.wantedId) || lock.IsExclusive()){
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

		// The owner is suspended, it waits in LockInternal() and does not touch its state
		Frame frame;
		frame.handoverMessage = "Components creation: the thread that needed '" + info.wantedId + "' entered a composite whose owner "
					"waited for a lock held by this thread, the components being created by the owner: " + suspendedIds;
		frame.owner = ownerId;
		frame.depth = lock.m_depth;
		frame.exclusiveDepth = lock.m_exclusiveDepth;
		frame.creating = std::move(lock.m_creating);
		frame.isHandover = lock.m_isHandover;
		lock.m_suspended.append(std::move(frame));

		lock.m_creating.clear();
		lock.m_depth = 1;
		lock.m_exclusiveDepth = 0;
		lock.m_isHandover = true;
		lock.m_owner.store(candidateId);

		registry.suspendedIn[ownerId].append(&lock);

		info.isGranted = true;
		info.condition.wakeAll();

		registry.handoverCount.ref();

		return;
	}

	// No thread of the circle can be let in now: each of them needs a component being created by the thread it waits for,
	// waits for an owner that changes the composite as a whole, or is a suspended owner itself.
	// A thread that entered the lock of a suspended owner of the circle and is not part of it will leave that lock:
	// the circle is checked again then, it cannot be called unresolvable (yet).
	for (Qt::HANDLE circleId : std::as_const(circle)){
		const auto suspendedIter = registry.suspendedIn.constFind(circleId);
		if (suspendedIter == registry.suspendedIn.cend()){
			continue;
		}

		for (const CCompositeLock* lockPtr : *suspendedIter){
			const Qt::HANDLE ownerId = lockPtr->m_owner.load();
			if ((ownerId != nullptr) && !circle.contains(ownerId)){
				return;
			}
		}
	}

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
			messages.append("Components creation: the threads wait for each other and none of them can be let in, the thread needs " + wantedText +
						" of a composite, which cannot be given out before a thread that waits for this thread continues "
						"(a circular dependency of the components, an unfavorable order of the threads, "
						"or the composite is being changed as a whole)");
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


void CCompositeLock::BeginExclusive()
{
	// The same rules as for the list of the created subcomponents
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());

	++m_exclusiveDepth;

	// The scope only keeps other threads out. A thread that entered the lock above a suspended owner changes
	// the composite while the suspended owner is inside it, creating its subcomponents. Without the hand-over this
	// thread would have waited until the owner left (forever in a circle). The change cannot be deferred here, so it
	// is reported, once for the outermost scope
	if (!m_isHandover || (m_exclusiveDepth > 1)){
		return;
	}

	QByteArray suspendedIds;
	{
		QMutexLocker locker(&m_registryPtr->mutex);

		for (const Frame& frame : std::as_const(m_suspended)){
			for (const QByteArray& id : frame.creating){
				suspendedIds += suspendedIds.isEmpty() ? id : (", " + id);
			}
		}
	}

	// Written without the registry mutex, like the other messages
	qCritical(
				"Components creation: a composite is changed as a whole (context change or teardown) by a thread that "
				"entered it above a suspended owner, which continues afterwards on the changed composite; "
				"the components being created by the suspended owner: %s",
				suspendedIds.constData());
}


void CCompositeLock::EndExclusive()
{
	Q_ASSERT(m_owner.load(std::memory_order_relaxed) == QThread::currentThreadId());
	Q_ASSERT(m_exclusiveDepth > 0);

	--m_exclusiveDepth;
}


} // namespace icomp


