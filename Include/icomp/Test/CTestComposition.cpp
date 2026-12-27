// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/Test/CTestComposition.h>


// ACF includes
#include <istd/CIdManipBase.h>
#include <icomp/CCompositeComponentContext.h>
#include <icomp/CMultiReferenceAttribute.h>
#include <icomp/CReferenceAttribute.h>


namespace
{


const QByteArray s_packageId = "TestPck";
const QByteArray s_nodeTypeId = "TestNode";


void SplitPath(const QByteArray& path, QByteArray& compositeId, QByteArray& nodeId)
{
	istd::CIdManipBase::SplitId(path, compositeId, nodeId);
}


} // namespace


// public methods of the class CTestNodeComp

CTestNodeComp::Handler CTestNodeComp::s_createdHandler;
CTestNodeComp::Handler CTestNodeComp::s_destroyedHandler;


void CTestNodeComp::SetHandlers(const Handler& createdHandler, const Handler& destroyedHandler)
{
	s_createdHandler = createdHandler;
	s_destroyedHandler = destroyedHandler;
}


QByteArray CTestNodeComp::GetPath() const
{
	const icomp::IComponentContextSharedPtr contextPtr = GetComponentContext();
	if ((contextPtr == nullptr) || (contextPtr->GetParentContext() == nullptr)){
		return QByteArray();
	}

	return contextPtr->GetParentContext()->GetContextId() + "/" + contextPtr->GetContextId();
}


QByteArray CTestNodeComp::GetReferencePath() const
{
	return GetPathOf(m_referenceCompPtr.GetPtr());
}


QByteArray CTestNodeComp::GetReferencePathAt(int index) const
{
	return GetPathOf(m_referencesCompPtr[index]);
}


// reimplemented (ITestNode)

const CTestNodeComp& CTestNodeComp::GetNode() const
{
	return *this;
}


// protected methods

// reimplemented (icomp::CComponentBase)

void CTestNodeComp::OnComponentCreated()
{
	BaseClass::OnComponentCreated();

	if (s_createdHandler){
		s_createdHandler(GetPath(), *this);
	}
}


void CTestNodeComp::OnComponentDestroyed()
{
	if (s_destroyedHandler){
		s_destroyedHandler(GetPath(), *this);
	}

	BaseClass::OnComponentDestroyed();
}


// private methods

QByteArray CTestNodeComp::GetPathOf(const ITestNode* nodePtr)
{
	return (nodePtr != nullptr) ? nodePtr->GetNode().GetPath() : QByteArray();
}


// public methods of the class CTestComposition

CTestComposition::CTestComposition()
{
	// The static info of the component class is initialized here: the threads of the tests create the first components
	// at the same time, and with MSVC the local statics are not thread-safe
	m_package.RegisterEmbeddedComponentInfo(s_nodeTypeId, &CTestNodeComp::InitStaticInfo(nullptr));
	m_environment.RegisterEmbeddedComponentInfo(s_packageId, &m_package);
}


CTestComposition::~CTestComposition()
{
	m_rootPtr.reset();

	CTestNodeComp::SetHandlers(CTestNodeComp::Handler(), CTestNodeComp::Handler());
}


void CTestComposition::AddNode(const QByteArray& path)
{
	QByteArray compositeId;
	QByteArray nodeId;
	SplitPath(path, compositeId, nodeId);

	icomp::IRegistry* registryPtr = m_rootRegistry.GetEmbeddedRegistry(compositeId);
	if (registryPtr == nullptr){
		registryPtr = m_rootRegistry.InsertEmbeddedRegistry(compositeId);

		m_rootRegistry.InsertElementInfo(compositeId, icomp::CComponentAddress(QByteArray(), compositeId));
	}

	registryPtr->InsertElementInfo(nodeId, icomp::CComponentAddress(s_packageId, s_nodeTypeId));
	registryPtr->SetElementExported(nodeId, nodeId);
}


void CTestComposition::SetReference(const QByteArray& path, const QByteArray& targetPath)
{
	SetReferenceAttribute(path, "Reference", Paths() << targetPath, false);
}


void CTestComposition::SetReferences(const QByteArray& path, const Paths& targetPaths)
{
	SetReferenceAttribute(path, "References", targetPaths, true);
}


void CTestComposition::ExportInterface(const QByteArray& path)
{
	QByteArray compositeId;
	QByteArray nodeId;
	SplitPath(path, compositeId, nodeId);

	m_rootRegistry.GetEmbeddedRegistry(compositeId)->SetElementInterfaceExported(
				nodeId,
				istd::CClassInfo::GetInfo<ITestNode>().GetName());
}


void CTestComposition::ExportComposite(const QByteArray& compositeId, const QByteArray& exportId)
{
	m_rootRegistry.SetElementExported(exportId, compositeId);
}


void CTestComposition::CreateComposites()
{
	m_rootInfoPtr.reset(new icomp::CCompositeComponentStaticInfo(m_rootRegistry, m_environment, nullptr));
	m_rootContextPtr.reset(new icomp::CCompositeComponentContext(
				&m_rootElement,
				m_rootInfoPtr.get(),
				&m_rootRegistry,
				&m_environment,
				nullptr,
				""));

	m_rootPtr.reset(new icomp::CCompositeComponent(true));
	m_rootPtr->SetComponentContext(m_rootContextPtr, nullptr, false);

	const icomp::IRegistry::Ids compositeIds = m_rootRegistry.GetElementIds();
	for (const QByteArray& compositeId : compositeIds){
		m_rootPtr->GetSubcomponent(compositeId);
	}
}


void CTestComposition::Deinitialize()
{
	m_rootContextPtr.reset();
	m_rootPtr->SetComponentContext(icomp::IComponentContextSharedPtr(), nullptr, false);
}


icomp::CCompositeComponent& CTestComposition::GetComposite(const QByteArray& compositeId) const
{
	return dynamic_cast<icomp::CCompositeComponent&>(*m_rootPtr->GetSubcomponent(compositeId));
}


const CTestNodeComp* CTestComposition::GetNode(const QByteArray& path) const
{
	QByteArray compositeId;
	QByteArray nodeId;
	SplitPath(path, compositeId, nodeId);

	return dynamic_cast<const CTestNodeComp*>(GetComposite(compositeId).GetSubcomponent(nodeId).get());
}


const ITestNode* CTestComposition::GetExportedNode(const QByteArray& path) const
{
	return static_cast<const ITestNode*>(m_rootPtr->GetInterface(istd::CClassInfo::GetInfo<ITestNode>(), path));
}


// private methods

void CTestComposition::SetReferenceAttribute(
			const QByteArray& path,
			const QByteArray& attributeId,
			const Paths& targetPaths,
			bool isMultiple)
{
	QByteArray compositeId;
	QByteArray nodeId;
	SplitPath(path, compositeId, nodeId);

	bool isExported = false;
	QList<QByteArray> targetIds;
	for (const QByteArray& targetPath : targetPaths){
		QByteArray targetCompositeId;
		QByteArray targetNodeId;
		SplitPath(targetPath, targetCompositeId, targetNodeId);

		isExported = (targetCompositeId != compositeId);
		targetIds.append(isExported ? targetPath : targetNodeId);
	}

	const QByteArray typeName = isMultiple ? icomp::CMultiReferenceAttribute::GetTypeName() : icomp::CReferenceAttribute::GetTypeName();

	icomp::IRegistryElement& nodeElement = *m_rootRegistry.GetEmbeddedRegistry(compositeId)->GetElementInfo(nodeId)->elementPtr;
	icomp::IRegistryElement::AttributeInfo* attributeInfoPtr = nodeElement.InsertAttributeInfo(attributeId, typeName);
	if (isExported){
		// The value is defined by the composite, whose siblings are the other composites
		attributeInfoPtr->exportId = nodeId + attributeId;

		icomp::IRegistryElement& compositeElement = *m_rootRegistry.GetElementInfo(compositeId)->elementPtr;
		attributeInfoPtr = compositeElement.InsertAttributeInfo(nodeId + attributeId, typeName);
	}

	if (isMultiple){
		icomp::CMultiReferenceAttribute* attributePtr = new icomp::CMultiReferenceAttribute;
		for (const QByteArray& targetId : targetIds){
			attributePtr->InsertValue(targetId);
		}

		attributeInfoPtr->attributePtr.SetPtr(attributePtr);
	}
	else{
		attributeInfoPtr->attributePtr.SetPtr(new icomp::CReferenceAttribute(targetIds.first()));
	}
}


