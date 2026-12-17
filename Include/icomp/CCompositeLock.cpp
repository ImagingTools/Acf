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


// Registry of the waiting threads and the guard of the state of all the locks

struct CCompositeLock::Registry
{
	Registry()
		:isHandoverEnabled((qEnvironmentVariableIsSet("ACF_COMPOSITE_LOCK_HANDOVER") && (qEnvironmentVariableIntValue("ACF_COMPOSITE_LOCK_HANDOVER") == 0)) ? 0 : 1)
	{
	}

	QMutex mutex;

	/**
		Thread -> the lock it waits for.
	*/
	QHash<Qt::HANDLE, WaitInfo*> waiting;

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
	LockInternal(wantedId, -1);
}


bool CCompositeLock::TryLockFor(int timeoutMs, const QByteArray& wantedId)
{
	return LockInternal(wantedId, timeoutMs);
}


void CCompositeLock::Unlock()
{
	Registry& registry = GetRegistry();

	QMutexLocker locker(&registry.mutex);

	Q_ASSERT(!m_frames.isEmpty());
	Q_ASSERT(m_frames.last().owner == QThread::currentThreadId());

	Frame& top = m_frames.last();
	if (--top.depth > 0){
		return;
	}

	Q_ASSERT(top.creating.isEmpty());

	m_frames.removeLast();

	m_condition.wakeAll();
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


bool CCompositeLock::LockInternal(const QByteArray& wantedId, int timeoutMs)
{
	Registry& registry = GetRegistry();
	const Qt::HANDLE threadId = QThread::currentThreadId();

	QMutexLocker locker(&registry.mutex);

	if (m_frames.isEmpty()){
		m_frames.append(Frame(threadId));

		return true;
	}

	if (m_frames.last().owner == threadId){
		++m_frames.last().depth;

		return true;
	}

	WaitInfo info;
	info.lockPtr = this;
	info.wantedId = wantedId;
	registry.waiting.insert(threadId, &info);

	QElapsedTimer timer;
	timer.start();

	bool retVal = true;
	while (!info.isGranted){
		if (m_frames.isEmpty()){
			m_frames.append(Frame(threadId));

			break;
		}

		ResolveDeadlock(registry, threadId);
		if (info.isGranted){
			break;
		}

		if (timeoutMs < 0){
			m_condition.wait(&registry.mutex);

			continue;
		}

		const qint64 timeLeft = timeoutMs - timer.elapsed();
		if (timeLeft <= 0 || !m_condition.wait(&registry.mutex, static_cast<unsigned long>(timeLeft))){
			// The lock could be given to the thread while it was timing out
			if (!info.isGranted && !m_frames.isEmpty()){
				retVal = false;

				break;
			}
		}
	}

	registry.waiting.remove(threadId);

	if (!info.handoverMessage.isEmpty()){
		locker.unlock();

		qWarning("%s", info.handoverMessage.constData());
	}

	return retVal;
}


bool CCompositeLock::IsCreating(const QByteArray& componentId) const
{
	if (componentId.isEmpty()){
		return false;
	}

	for (const Frame& frame : m_frames){
		if (frame.creating.contains(componentId)){
			return true;
		}
	}

	return false;
}


void CCompositeLock::ResolveDeadlock(Registry& registry, Qt::HANDLE threadId)
{
	if (registry.isHandoverEnabled.loadRelaxed() == 0){
		return;
	}

	// The circle of the threads: each of them waits for the lock that the next one owns
	QList<Qt::HANDLE> circle;
	Qt::HANDLE currentId = threadId;
	for (;;){
		const auto waitingIter = registry.waiting.constFind(currentId);
		if (waitingIter == registry.waiting.cend() || (*waitingIter)->isGranted){
			return;
		}

		const CCompositeLock& lock = *(*waitingIter)->lockPtr;
		if (lock.m_frames.isEmpty()){
			return;
		}

		circle.append(currentId);

		currentId = lock.m_frames.last().owner;
		if (currentId == threadId){
			break;
		}

		if (circle.contains(currentId)){
			// A circle that this thread did not close
			return;
		}
	}

	for (Qt::HANDLE candidateId : std::as_const(circle)){
		WaitInfo& info = *registry.waiting.value(candidateId);
		CCompositeLock& lock = *info.lockPtr;

		// The component that is being created by a suspended owner must not be given out before it is finished
		if (lock.IsCreating(info.wantedId)){
			continue;
		}

		QByteArray suspended;
		for (const Frame& frame : std::as_const(lock.m_frames)){
			for (const QByteArray& id : frame.creating){
				suspended += suspended.isEmpty() ? id : (", " + id);
			}
		}

		info.handoverMessage = "Components creation: the thread that needs '" + info.wantedId + "' enters a composite whose owner "
					"waits for a lock held by this thread, the components being created by the owner: " + suspended;

		lock.m_frames.append(Frame(candidateId));
		info.isGranted = true;

		lock.m_condition.wakeAll();

		registry.handoverCount.ref();

		return;
	}

	// Every thread of the circle needs a component that is being created by the one it waits for
	for (Qt::HANDLE circleId : std::as_const(circle)){
		WaitInfo& info = *registry.waiting.value(circleId);
		if (info.isReported){
			return;
		}

		info.isReported = true;

		qCritical("Components creation: the components wait for each other (circular dependency), the thread needs '%s' of a composite, "
					"which is being created by the thread that waits for it", info.wantedId.constData());
	}
}


void CCompositeLock::BeginCreation(const QByteArray& componentId)
{
	Registry& registry = GetRegistry();

	QMutexLocker locker(&registry.mutex);

	Q_ASSERT(!m_frames.isEmpty() && m_frames.last().owner == QThread::currentThreadId());

	m_frames.last().creating.append(componentId);
}


void CCompositeLock::EndCreation()
{
	Registry& registry = GetRegistry();

	QMutexLocker locker(&registry.mutex);

	Q_ASSERT(!m_frames.isEmpty() && m_frames.last().owner == QThread::currentThreadId());
	Q_ASSERT(!m_frames.last().creating.isEmpty());

	m_frames.last().creating.removeLast();
}


} // namespace icomp


