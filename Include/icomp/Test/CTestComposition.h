// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// STL includes
#include <functional>
#include <memory>

// Qt includes
#include <QtCore/QByteArray>
#include <QtCore/QList>

// ACF includes
#include <istd/IPolymorphic.h>
#include <icomp/CComponentBase.h>
#include <icomp/CCompositeComponent.h>
#include <icomp/CCompositeComponentStaticInfo.h>
#include <icomp/CEnvironmentManagerBase.h>
#include <icomp/CPackageStaticInfo.h>
#include <icomp/CRegistry.h>
#include <icomp/CRegistryElement.h>


class CTestNodeComp;


/**
	Interface of the components in \c CTestComposition.
*/
class ITestNode: virtual public istd::IPolymorphic
{
public:
	virtual const CTestNodeComp& GetNode() const = 0;
};


/**
	Component that references other components and runs the code of the test when it is created and destroyed.
*/
class CTestNodeComp: public icomp::CComponentBase, virtual public ITestNode
{
public:
	typedef icomp::CComponentBase BaseClass;

	/**
		Called with the path of the component, e.g. "A/x".
	*/
	typedef std::function<void(const QByteArray& path, const CTestNodeComp& node)> Handler;

	I_BEGIN_COMPONENT(CTestNodeComp);
		I_REGISTER_INTERFACE(ITestNode);
		I_ASSIGN(m_referenceCompPtr, "Reference", "Referenced component", false, "Reference");
		I_ASSIGN_MULTI_0(m_referencesCompPtr, "References", "Referenced components", false);
	I_END_COMPONENT;

	/**
		Sets the code of the test. It must not be changed while components are created or destroyed.
	*/
	static void SetHandlers(const Handler& createdHandler, const Handler& destroyedHandler);

	QByteArray GetPath() const;

	/**
		Path of the component that the reference points to, empty if it is not resolved.
	*/
	QByteArray GetReferencePath() const;

	/**
		The same for an element of the list of references.
	*/
	QByteArray GetReferencePathAt(int index) const;

	// reimplemented (ITestNode)
	virtual const CTestNodeComp& GetNode() const override;

protected:
	// reimplemented (icomp::CComponentBase)
	virtual void OnComponentCreated() override;
	virtual void OnComponentDestroyed() override;

private:
	static QByteArray GetPathOf(const ITestNode* nodePtr);

	I_REF(ITestNode, m_referenceCompPtr);
	I_MULTIREF(ITestNode, m_referencesCompPtr);

	static Handler s_createdHandler;
	static Handler s_destroyedHandler;
};


/**
	Real composite components with \c CTestNodeComp components, like the ones created from a registry file.

	A component is identified by its path "Composite/node". A reference within a composite is stored in the component,
	a reference to another composite is exported by the own composite, like in a registry.
	The composites and their components are created on demand, by the thread that needs them first.
*/
class CTestComposition
{
public:
	typedef QList<QByteArray> Paths;

	CTestComposition();
	~CTestComposition();

	void AddNode(const QByteArray& path);

	/**
		Sets the reference of a component. The path of a composite stands for the interface that it exports,
		see \c ExportInterface().
	*/
	void SetReference(const QByteArray& path, const QByteArray& targetPath);

	/**
		Sets the list of references of a component. The components have to be all in the same composite as this one,
		or all in other composites.
	*/
	void SetReferences(const QByteArray& path, const Paths& targetPaths);

	/**
		Lets the composite export the interface \c ITestNode of the component.
	*/
	void ExportInterface(const QByteArray& path);

	/**
		Lets the root export a composite as a whole. Its components are then reached through the root by the path
		"exportId/node".
	*/
	void ExportComposite(const QByteArray& compositeId, const QByteArray& exportId);

	/**
		Creates the composites, but none of their components. Nothing can be added after that.
	*/
	void CreateComposites();

	/**
		Takes the contexts of all composites away, like the owner of the composition at the end.
	*/
	void Deinitialize();

	icomp::CCompositeComponent& GetComposite(const QByteArray& compositeId) const;

	/**
		Gets the component and creates it if needed. It is null, if the composite did not give it out.
	*/
	const CTestNodeComp* GetNode(const QByteArray& path) const;

	/**
		Gets the interface that the root gives out for an exported path. It is null, if the path is not resolved.
	*/
	const ITestNode* GetExportedNode(const QByteArray& path) const;

private:
	void SetReferenceAttribute(const QByteArray& path, const QByteArray& attributeId, const Paths& targetPaths, bool isMultiple);

	icomp::CPackageStaticInfo m_package;
	icomp::CEnvironmentManagerBase m_environment;
	icomp::CRegistry m_rootRegistry;
	icomp::CRegistryElement m_rootElement;
	std::unique_ptr<icomp::CCompositeComponentStaticInfo> m_rootInfoPtr;
	icomp::IComponentContextSharedPtr m_rootContextPtr;
	std::unique_ptr<icomp::CCompositeComponent> m_rootPtr;
};


