// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QWaitCondition>
#include <QtCore/QThread>


namespace icomp
{


/**
	Recursive lock of a composite component that serializes the creation of its subcomponents.

	A composite holds the lock while it creates a subcomponent, and the creation runs the code of the component
	(\c OnComponentCreated), which can need subcomponents of other composites. With plain recursive mutexes two threads
	that create components at the same time can wait for the locks of each other forever: one holds the lock of the
	composite A and needs B, the other holds B and needs A.

	Such a wait never ends, so this lock changes the behavior only there. Like a recursive mutex it lets one thread
	at a time into a composite. When the threads wait in a closed circle for the locks, and the component that one of
	them needs is not being created by the thread that it waits for, the thread enters the lock above the suspended owner,
	creates what it needs, leaves, and the owner continues. This is the order in which a single thread would create the
	same components by recursion, and the suspended owner does not run in the meantime.
	The thread never gets a component that is being created by the suspended owner (a real circular dependency of the
	components): it waits as before, and the circle is reported.

	Setting the environment variable \c ACF_COMPOSITE_LOCK_HANDOVER to \c 0 turns the hand-over off.

	All the locks of the process keep their state under one registry mutex. It is held for a few instructions only and
	never while the code of a component runs.
*/
class CCompositeLock
{
public:
	/**
		Takes the lock for the scope.
	*/
	class CLocker
	{
	public:
		/**
			\param	wantedId	ID of the subcomponent the thread is going to get from the composite, if any.
								It decides whether the thread may enter the lock of a suspended owner.
		*/
		explicit CLocker(CCompositeLock& lock, const QByteArray& wantedId = QByteArray());
		~CLocker();

	private:
		CCompositeLock& m_lock;
	};

	/**
		Marks a subcomponent as being created by the owner of the lock for the scope.
	*/
	class CCreationScope
	{
	public:
		CCreationScope(CCompositeLock& lock, const QByteArray& componentId);
		~CCreationScope();

	private:
		CCompositeLock& m_lock;
	};

	CCompositeLock() = default;
	CCompositeLock(const CCompositeLock&) = delete;
	CCompositeLock& operator=(const CCompositeLock&) = delete;

	/**
		Waits until the thread owns the lock. The owner can call it again, each call needs its own \c Unlock().
	*/
	void Lock(const QByteArray& wantedId = QByteArray());

	/**
		Do the same as \c Lock(), but gives up after the given time.
		\return	true, if the thread owns the lock.
	*/
	bool TryLockFor(int timeoutMs, const QByteArray& wantedId = QByteArray());

	void Unlock();

	/**
		Number of the hand-overs since the start of the process.
	*/
	static int GetHandoverCount();

	/**
		Turns the hand-over on or off for the process. It is on by default, \c ACF_COMPOSITE_LOCK_HANDOVER=0 turns it off.
	*/
	static void SetHandoverEnabled(bool isEnabled);

private:
	struct Frame
	{
		explicit Frame(Qt::HANDLE ownerId)
			:owner(ownerId)
		{
		}

		Qt::HANDLE owner;
		int depth = 1;
		/**
			Subcomponents the owner is creating, the last one is the innermost.
		*/
		QList<QByteArray> creating;
	};

	struct WaitInfo
	{
		CCompositeLock* lockPtr = nullptr;
		QByteArray wantedId;
		bool isGranted = false;
		bool isReported = false;
		QByteArray handoverMessage;
	};

	struct Registry;

	static Registry& GetRegistry();

	bool LockInternal(const QByteArray& wantedId, int timeoutMs);
	bool IsCreating(const QByteArray& componentId) const;

	/**
		Looks for the circle of the waiting threads that the given thread has just joined, and lets one of them in.
		The registry mutex is locked by the caller.
	*/
	static void ResolveDeadlock(Registry& registry, Qt::HANDLE threadId);

	void BeginCreation(const QByteArray& componentId);
	void EndCreation();

private:
	/**
		The owners, the last one is the current owner, the ones before it are suspended.
		It is empty if the lock is free. Guarded by the registry mutex.
	*/
	QList<Frame> m_frames;
	QWaitCondition m_condition;
};


} // namespace icomp


