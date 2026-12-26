// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// STL includes
#include <atomic>

// Qt includes
#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QSet>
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
	same components by recursion.
	The thread is never let in to get a component that is being created by the owner or a suspended owner: it waits as
	before, and the circle is reported. A thread that is already inside the lock above a suspended owner cannot wait for
	such a component, it can check it with \c IsCreatedBySuspendedOwner().

	Not every circle is resolved, and a reported circle is not always a circular dependency of the components.
	A suspended owner is not let in anywhere until the threads above it have left. If one of them needs a component that
	this owner is still creating, all of them wait forever, although a single thread could create the same components.
	Two threads are enough for that. Without the hand-over such threads would already wait forever in the first circle.

	Only a thread that waits for a named subcomponent can be let in. A thread that waits without a subcomponent ID
	is never let in, and nobody enters a lock while its owner or a suspended owner below it is in a \c CExclusiveScope
	(changing the context of the composite, tearing it down). A thread that is already inside the lock above
	a suspended owner is not stopped when it starts such a scope itself: the change cannot be deferred, so it is reported.

	The suspended owner does not continue before every thread that entered the lock above it has left it, even if the lock
	it waits for becomes free in the meantime or its \c TryLockFor() times out: the thread stays inside \c Lock() or
	\c TryLockFor() until then.

	Setting the environment variable \c ACF_COMPOSITE_LOCK_HANDOVER to \c 0 turns the hand-over off.

	A free lock and a lock owned by the calling thread are taken without any mutex. Only a thread that has to wait uses
	the registry mutex, which keeps the state of the waiting threads of the process, and a thread that releases a lock
	for which a thread waits (rarely also when a thread waits for another lock whose address has the same hash).
	It is never held while the code of a component runs, and the messages are written after it is released.

	Each binary that links this static library (an application and the DLLs of the packages) starts with its own registry.
	A circle is found only among the locks of one registry, so the binary that loads a package hands its registry
	to the package with \c ShareRegistry(). \c ipackage::CPackagesLoaderComp does it for each package before it uses
	the package. A circle through the locks of binaries with different registries is not resolved, the threads wait
	as with a recursive mutex.
	A lock always uses the registry that its binary had when it constructed the lock, also when it is locked or unlocked
	by the code of another binary: the waiting thread and the thread that wakes it use the same mutex, so no wake-up
	is lost. \c GetHandoverCount() and \c SetHandoverEnabled() concern the registry that the calling binary uses.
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

		CLocker(const CLocker&) = delete;
		CLocker& operator=(const CLocker&) = delete;

	private:
		CCompositeLock& m_lock;
	};

	/**
		Marks the scope of the owner as exclusive: while it lasts, no other thread enters the lock above the owner,
		even if the owner waits for a lock held by that thread. Used for the operations that change the composite as
		a whole (context changes, teardown), which must not interleave with the work of another thread.
		If the owner itself entered the lock above a suspended owner, the operation interleaves with the work of
		the suspended owner, which continues afterwards on the changed composite. It is reported with \c qCritical().
	*/
	class CExclusiveScope
	{
	public:
		explicit CExclusiveScope(CCompositeLock& lock);
		~CExclusiveScope();

		CExclusiveScope(const CExclusiveScope&) = delete;
		CExclusiveScope& operator=(const CExclusiveScope&) = delete;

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

		CCreationScope(const CCreationScope&) = delete;
		CCreationScope& operator=(const CCreationScope&) = delete;

	private:
		CCompositeLock& m_lock;
	};

	CCompositeLock();

	/**
		Reports a lock that is destroyed while a thread owns it or waits for it: the registry would keep its address.
	*/
	~CCompositeLock();

	CCompositeLock(const CCompositeLock&) = delete;
	CCompositeLock& operator=(const CCompositeLock&) = delete;

	/**
		Waits until the thread owns the lock. The owner can call it again, each call needs its own \c Unlock().
		\param	wantedId	ID of the subcomponent the thread needs from the composite. With an empty ID the thread is
							never let in above a suspended owner.
	*/
	void Lock(const QByteArray& wantedId = QByteArray());

	/**
		Do the same as \c Lock(), but gives up after the given time.
		A thread that is the suspended owner of a lock can stay longer, until the threads that entered that lock above it
		have left it.
		\return	true, if the thread owns the lock.
	*/
	bool TryLockFor(int timeoutMs, const QByteArray& wantedId = QByteArray());

	void Unlock();

	/**
		Checks whether the given subcomponent is being created by a suspended owner of the lock.
		Only the owner of the lock may call it. Such a subcomponent must not be used: its creation can finish only after
		the calling thread leaves the lock.
	*/
	bool IsCreatedBySuspendedOwner(const QByteArray& componentId) const;

	/**
		Number of the hand-overs since the start of the process, in the locks of the registry that the calling binary uses.
	*/
	static int GetHandoverCount();

	/**
		Turns the hand-over on or off for the locks of the registry that the calling binary uses.
		It is on by default, \c ACF_COMPOSITE_LOCK_HANDOVER=0 turns it off.
	*/
	static void SetHandoverEnabled(bool isEnabled);

	/**
		Function of another binary that calls \c UseRegistry() there. Each package exports it, see \c I_EXPORT_PACKAGE.
	*/
	typedef bool (*UseRegistryFunc)(void* registryPtr, quint32 layoutId);

	/**
		Hands the registry of the calling binary to the binary of the given function.
		It must be called before the other binary constructs its locks: the existing ones keep their registry.
		\return	true, if both binaries use the same registry now.
	*/
	static bool ShareRegistry(UseRegistryFunc useRegistryFunc);

	/**
		Takes the registry of another binary for all locks that the calling binary constructs from now on.
		It is not called directly, but by \c ShareRegistry() of the other binary.
		\param	layoutId	describes the layout of the objects in the registry, both binaries access them.
		\return	true, if the calling binary uses the given registry now. It keeps its registry, if the other binary was built
				with another layout, or if it already uses the registry of a third binary.
	*/
	static bool UseRegistry(void* registryPtr, quint32 layoutId);

private:
	friend class CCompositeLockTestAccess;
	friend class CCompositeComponentTestAccess;

	/**
		Saved state of an owner that is suspended by a thread entering the lock above it.
	*/
	struct Frame
	{
		Qt::HANDLE owner = nullptr;
		int depth = 0;
		int exclusiveDepth = 0;
		QList<QByteArray> creating;
		bool isHandover = false;

		/**
			Describes the hand-over to the thread that entered above this owner. It is written when that thread leaves the lock:
			the message handler could need a lock of the suspended owner.
		*/
		QByteArray handoverMessage;
	};

	struct WaitInfo
	{
		/**
			The lock the thread waits to enter. It is null, if the thread owns the lock it needed, but waits until it stops
			being a suspended owner.
		*/
		CCompositeLock* lockPtr = nullptr;
		QByteArray wantedId;
		bool isGranted = false;
		bool isReported = false;
	};

	struct Registry;

	static Registry& GetRegistry();
	static quint32 GetRegistryLayoutId();

	/**
		The registry that the binary uses, its own or one of another binary. It is published by an atomic pointer that is initialized at compile time,
		because the thread-safe initialization of the local statics is turned off for MSVC (/Zc:threadSafeInit-).
	*/
	static std::atomic<Registry*> s_registryPtr;

	bool TryLockFast(Qt::HANDLE threadId);
	bool LockInternal(const QByteArray& wantedId, int timeoutMs);

	/**
		Checks whether the current or a suspended owner is creating the given subcomponent.
		The registry mutex is locked by the caller and the owners do not run.
	*/
	bool IsCreating(const QByteArray& componentId) const;

	/**
		Checks whether the current or a suspended owner is in a \c CExclusiveScope.
		The registry mutex is locked by the caller and the owners do not run.
	*/
	bool IsExclusive() const;

	/**
		Looks for a circle of the waiting threads that contains the given thread, and lets one of them in.
		The messages to be written after the registry mutex is released are added to \c messages.
		The registry mutex is locked by the caller.
	*/
	static void ResolveDeadlock(Registry& registry, Qt::HANDLE threadId, QList<QByteArray>& messages);

	/**
		Threads that must leave a lock before the given waiting thread can continue: the owner of the lock it waits for,
		and the threads that entered the locks above it, where it is a suspended owner.
	*/
	static QList<Qt::HANDLE> GetBlockers(const Registry& registry, Qt::HANDLE threadId, const WaitInfo& info);

	/**
		All waiting threads mutually reachable with the requester, or an empty list if there is no cycle.
	*/
	static QList<Qt::HANDLE> FindCycleMembers(const Registry& registry, Qt::HANDLE startId);

	void BeginCreation(const QByteArray& componentId);
	void EndCreation();
	void BeginExclusive();
	void EndExclusive();

private:
	/**
		Registry that the binary used when it constructed the lock. All threads wait for the lock and are woken through its mutex,
		whichever binary runs the code that locks or unlocks it.
	*/
	Registry* const m_registryPtr;

	/**
		Thread that runs in the lock: the owner, or the thread that entered it last above the suspended owners.
		Null if the lock is free.
	*/
	std::atomic<Qt::HANDLE> m_owner{nullptr};

	/**
		Number of the threads that wait in \c LockInternal() for this lock. Only the destructor uses it:
		\c Unlock() must not read it after it has released the lock, see there.
	*/
	std::atomic<int> m_waitingCount{0};

	// State of the current owner. It is changed by the owner, or under the registry mutex while the owner waits.

	int m_depth = 0;

	/**
		Number of the nested \c CExclusiveScope of the current owner.
	*/
	int m_exclusiveDepth = 0;

	/**
		Subcomponents the current owner is creating, the last one is the innermost.
	*/
	QList<QByteArray> m_creating;

	/**
		True, if the current owner entered the lock above a suspended owner.
	*/
	bool m_isHandover = false;

	/**
		Suspended owners, the last one is the one directly below the current owner. Guarded by the registry mutex.
	*/
	QList<Frame> m_suspended;

	QWaitCondition m_condition;
};


} // namespace icomp


