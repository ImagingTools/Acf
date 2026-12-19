// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/Test/CSimComponentWrapTest.h>


// STL includes
#include <memory>

// ACF includes
#include <itest/CStandardTestExecutor.h>
#include <istd/IChangeable.h>
#include <imod/CSingleModelObserverBase.h>
#include <icomp/CComponentBase.h>
#include <icomp/ICompositeComponent.h>
#include <icomp/TModelCompWrap.h>
#include <icomp/TSimComponentWrap.h>


namespace
{


/**
	What the component saw when it was destroyed as a component.
*/
struct DestroyInfo
{
	int destroyedCount = 0;

	/**
		The object was still the complete simulated component (and not only the base class part of it
		that remains in ~TComponentWrap()).
	*/
	bool wasCompleteObject = false;

	int number = 0;
};


DestroyInfo s_destroyInfo;


class CNumberData: virtual public istd::IChangeable
{
public:
	int number = 0;
};


/**
	The component of issue #294: the data is the first base, the component has an attribute and a reference.
*/
class CNumberDataComp: public CNumberData, public icomp::CComponentBase
{
public:
	typedef icomp::CComponentBase BaseClass;

	I_BEGIN_COMPONENT(CNumberDataComp);
		I_REGISTER_INTERFACE(istd::IChangeable);
		I_ASSIGN(m_numberAttrPtr, "Number", "Initial number", false, 1);
		I_ASSIGN(m_slaveCompPtr, "Slave", "Unused reference", false, "Slave");
	I_END_COMPONENT;

protected:
	// reimplemented (icomp::CComponentBase)
	virtual void OnComponentCreated() override
	{
		BaseClass::OnComponentCreated();

		number = *m_numberAttrPtr;
	}

	virtual void OnComponentDestroyed() override
	{
		++s_destroyInfo.destroyedCount;

		// Only the simulation wrapper is a composite component
		s_destroyInfo.wasCompleteObject = (dynamic_cast<const icomp::ICompositeComponent*>(this) != nullptr);

		// The attribute is still usable here
		s_destroyInfo.number = *m_numberAttrPtr;

		BaseClass::OnComponentDestroyed();
	}

private:
	I_ATTR(int, m_numberAttrPtr);
	I_REF(istd::IChangeable, m_slaveCompPtr);
};


class CTestObserver: public imod::CSingleModelObserverBase
{
};


} // namespace


void CSimComponentWrapTest::init()
{
	s_destroyInfo = DestroyInfo();
}


void CSimComponentWrapTest::testDestroy_ComponentWithAttributesIsDestroyedAsCompleteObject()
{
	{
		icomp::TSimSharedComponentPtr<CNumberDataComp> component;
		component->SetIntAttr("Number", 5);
		component->InitComponent();

		QCOMPARE(component->number, 5);
	}

	QCOMPARE(s_destroyInfo.destroyedCount, 1);
	QVERIFY(s_destroyInfo.wasCompleteObject);
	QCOMPARE(s_destroyInfo.number, 5);
}


void CSimComponentWrapTest::testDestroy_ModelComponentWithAttributesAndReferences()
{
	// The repro of issue #294: an access violation with MSVC at the end of the scope
	{
		icomp::TSimSharedComponentPtr<icomp::TModelCompWrap<CNumberDataComp>> model;
		model->SetIntAttr("Number", 7);
		model->InitComponent();

		QCOMPARE(model->number, 7);
	}

	QCOMPARE(s_destroyInfo.destroyedCount, 1);
	QVERIFY(s_destroyInfo.wasCompleteObject);
	QCOMPARE(s_destroyInfo.number, 7);
}


void CSimComponentWrapTest::testDestroy_ObserversOfTheModelAreDetached()
{
	CTestObserver observer;

	{
		icomp::TSimSharedComponentPtr<icomp::TModelCompWrap<CNumberDataComp>> model;
		model->SetIntAttr("Number", 1);
		model->InitComponent();

		imod::IModel* modelPtr = dynamic_cast<imod::IModel*>(model.get());
		QVERIFY(modelPtr != nullptr);
		QVERIFY(modelPtr->AttachObserver(&observer));
		QVERIFY(observer.IsModelAttached());
	}

	QCOMPARE(s_destroyInfo.destroyedCount, 1);
	QVERIFY(s_destroyInfo.wasCompleteObject);
	QVERIFY(!observer.IsModelAttached());
}


void CSimComponentWrapTest::testDestroy_NotInitializedComponentIsNotDestroyedAsComponent()
{
	{
		icomp::TSimSharedComponentPtr<icomp::TModelCompWrap<CNumberDataComp>> model;
		model->SetIntAttr("Number", 3);
	}

	QCOMPARE(s_destroyInfo.destroyedCount, 0);
}


void CSimComponentWrapTest::testDestroy_ContextIsReleased()
{
	std::weak_ptr<icomp::IComponentContext> contextPtr;

	{
		icomp::TSimSharedComponentPtr<icomp::TModelCompWrap<CNumberDataComp>> model;
		model->SetIntAttr("Number", 1);
		model->InitComponent();

		contextPtr = model->GetComponentContext();
		QVERIFY(!contextPtr.expired());
	}

	QVERIFY(contextPtr.expired());
}


I_ADD_TEST(CSimComponentWrapTest);


