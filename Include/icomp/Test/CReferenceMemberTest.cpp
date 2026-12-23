// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/Test/CReferenceMemberTest.h>


// STL includes
#include <atomic>
#include <memory>
#include <thread>

// Qt includes
#include <QtCore/QSemaphore>

// ACF includes
#include <itest/CStandardTestExecutor.h>
#include <istd/IChangeable.h>
#include <icomp/CComponentBase.h>
#include <icomp/TSimComponentWrap.h>


namespace
{


constexpr int s_timeoutMs = 3000;


class CTargetComp: public icomp::CComponentBase, virtual public istd::IChangeable
{
public:
	typedef icomp::CComponentBase BaseClass;

	I_BEGIN_COMPONENT(CTargetComp);
		I_REGISTER_INTERFACE(istd::IChangeable);
	I_END_COMPONENT;
};


class CUserComp: public icomp::CComponentBase
{
public:
	typedef icomp::CComponentBase BaseClass;

	I_BEGIN_COMPONENT(CUserComp);
		I_ASSIGN(m_targetCompPtr, "Target", "Referenced component", false, "Target");
		I_ASSIGN_MULTI_0(m_targetsCompPtr, "Targets", "Referenced components", false);
	I_END_COMPONENT;

	bool ResolveTarget() const
	{
		return m_targetCompPtr.EnsureInitialized();
	}

	istd::IChangeable* GetTarget() const
	{
		return m_targetCompPtr.GetPtr();
	}

	bool ResolveTargets() const
	{
		return m_targetsCompPtr.EnsureInitialized();
	}

	istd::IChangeable* GetTargetAt(int index) const
	{
		return m_targetsCompPtr[index];
	}

private:
	I_REF(istd::IChangeable, m_targetCompPtr);
	I_MULTIREF(istd::IChangeable, m_targetsCompPtr);
};


/**
	Simulated parent whose first \c GetSubcomponent() call blocks until the test releases it,
	like a composite whose lock is held by another thread.
*/
class CBlockingUserComp: public icomp::TSimComponentWrap<CUserComp>
{
public:
	typedef icomp::TSimComponentWrap<CUserComp> BaseClass;

	mutable std::atomic<bool> isBlocking{true};
	mutable QSemaphore isInside;
	mutable QSemaphore release;
	mutable std::atomic<bool> wasReleased{false};
	mutable std::atomic<int> callCount{0};

	// Always release and join the worker before reporting a timeout to Qt Test.
	template<class Resolve, class ConcurrentOperation>
	bool RunWhileBlocked(Resolve resolve, ConcurrentOperation operation)
	{
		std::thread first(resolve);

		const bool entered = isInside.tryAcquire(1, s_timeoutMs);
		if (entered){
			operation();
		}

		release.release();
		first.join();

		return entered && wasReleased;
	}

	// reimplemented (icomp::ICompositeComponent)
	virtual icomp::IComponentSharedPtr GetSubcomponent(const QByteArray& componentId) const override
	{
		++callCount;

		if (isBlocking.exchange(false)){
			isInside.release();

			wasReleased = release.tryAcquire(1, s_timeoutMs);
		}

		return BaseClass::GetSubcomponent(componentId);
	}
};


// A composite exporting an interface of its nested target.
class CExportingUserComp: public CBlockingUserComp
{
public:
	virtual void* GetInterface(const istd::CClassInfo& interfaceType, const QByteArray& subId) override
	{
		icomp::IComponentSharedPtr targetPtr = GetSubcomponent("Target");

		return targetPtr ? targetPtr->GetInterface(interfaceType, subId) : nullptr;
	}
};


} // namespace


void CReferenceMemberTest::testReference_IsResolved()
{
	icomp::TSimSharedComponentPtr<CTargetComp> target;
	target->InitComponent();

	icomp::TSimSharedComponentPtr<CUserComp> user;
	user->SetRef("Target", target);
	user->InitComponent();

	QVERIFY(user->ResolveTarget());
	QCOMPARE(user->GetTarget(), dynamic_cast<istd::IChangeable*>(target.get()));
}


void CReferenceMemberTest::testReference_IsNotLockedWhileTheComponentIsGot()
{
	icomp::TSimSharedComponentPtr<CTargetComp> target;
	target->InitComponent();

	CBlockingUserComp user;
	user.SetRef("Target", target);
	user.InitComponent();

	// The first thread waits in GetSubcomponent() of the parent, the second one must be able to resolve
	// the same reference meanwhile: with the mutex of the member held there it would wait for the first one
	bool isFirstResolved = false;
	bool isSecondResolved = false;
	QVERIFY(user.RunWhileBlocked(
			[&](){ isFirstResolved = user.ResolveTarget(); },
			[&](){ isSecondResolved = user.ResolveTarget(); }));

	QVERIFY(isSecondResolved);
	QVERIFY(isFirstResolved);
	QCOMPARE(user.GetTarget(), dynamic_cast<istd::IChangeable*>(target.get()));
}


void CReferenceMemberTest::testReference_ExportedInterfaceIsResolvedWithoutMemberMutex()
{
	icomp::TSimSharedComponentPtr<CTargetComp> target;
	target->InitComponent();

	auto exporter = std::make_shared<CExportingUserComp>();
	exporter->SetRef("Target", target);
	exporter->InitComponent();

	icomp::TSimSharedComponentPtr<CUserComp> user;
	user->SetRef("Target", exporter);
	user->InitComponent();

	// The first lookup blocks inside GetInterface(). The second must resolve the same member
	// before the first can leave the exporting composite.
	istd::IChangeable* first = nullptr;
	istd::IChangeable* second = nullptr;
	QVERIFY(exporter->RunWhileBlocked(
			[&](){ first = user->GetTarget(); },
			[&](){ second = user->GetTarget(); }));

	QCOMPARE(first, dynamic_cast<istd::IChangeable*>(target.get()));
	QCOMPARE(second, first);
}


void CReferenceMemberTest::testReference_ReinitializationDuringResolutionIsNotBlocked()
{
	icomp::TSimSharedComponentPtr<CTargetComp> target;
	target->InitComponent();

	CBlockingUserComp user;
	user.SetRef("Target", target);
	user.InitComponent();

	// Reinitialization must proceed while the old lookup is blocked. Its result must be discarded.
	QVERIFY(user.RunWhileBlocked(
			[&](){ user.ResolveTarget(); },
			[&](){ user.SetComponentContext(icomp::IComponentContextSharedPtr(), nullptr, false); }));

	QCOMPARE(user.callCount.load(), 2);
}


void CReferenceMemberTest::testMultiReference_IsNotLockedWhileTheComponentsAreGot()
{
	icomp::TSimSharedComponentPtr<CTargetComp> target1;
	target1->InitComponent();
	icomp::TSimSharedComponentPtr<CTargetComp> target2;
	target2->InitComponent();

	CBlockingUserComp user;
	user.InsertMultiRef("Targets", target1);
	user.InsertMultiRef("Targets", target2);
	user.InitComponent();

	bool isFirstResolved = false;
	bool isSecondResolved = false;
	QVERIFY(user.RunWhileBlocked(
			[&](){ isFirstResolved = user.ResolveTargets(); },
			[&](){ isSecondResolved = user.ResolveTargets(); }));

	QVERIFY(isSecondResolved);
	QVERIFY(isFirstResolved);
	QCOMPARE(user.GetTargetAt(0), dynamic_cast<istd::IChangeable*>(target1.get()));
	QCOMPARE(user.GetTargetAt(1), dynamic_cast<istd::IChangeable*>(target2.get()));
}


I_ADD_TEST(CReferenceMemberTest);


