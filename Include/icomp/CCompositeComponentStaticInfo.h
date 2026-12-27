// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QHash>
#include <QtCore/QMap>
#include <QtCore/QSet>

// ACF includes
#include <istd/TDelPtr.h>

#include <icomp/IAttributeStaticInfo.h>
#include <icomp/IRegistry.h>
#include <icomp/CBaseComponentStaticInfo.h>


namespace icomp
{


class IComponentEnvironmentManager;
class IRegistriesManager;


class CCompositeComponentStaticInfo: public CBaseComponentStaticInfo
{
public:
	CCompositeComponentStaticInfo(
				const IRegistry& registry,
				const icomp::IComponentEnvironmentManager& manager,
				const IComponentStaticInfo* parentPtr = NULL);

	/**
		For each subcomponent the subcomponents of the same registry that its reference attributes point to.
		The references that are defined by the composite (exported attributes) and the factories are not included.
	*/
	typedef QHash<QByteArray, QSet<QByteArray>> SubcomponentReferences;

	const IRegistry& GetRegistry() const;

	const SubcomponentReferences& GetSubcomponentReferences() const;

	// reimplemented (icomp::IRealComponentStaticInfo)
	virtual IComponentUniquePtr CreateComponent() const override;

	//	reimplemented (icomp::IComponentStaticInfo)
	virtual int GetComponentType() const override;
	virtual const IComponentStaticInfo* GetEmbeddedComponentInfo(const QByteArray& embeddedId) const override;
	virtual const QString& GetDescription() const override;
	virtual const QString& GetKeywords() const override;

protected:
	/**
		Get the element info for the given element ID. Method works recurive for the complex ID's.
	*/
	const IRegistry::ElementInfo* GetElementInfoFromRegistry(
				const IRegistry& registry,
				const QByteArray& elementId,
				const icomp::IRegistriesManager& manager) const;

	class AttrAsOptionalDelegator: virtual public IAttributeStaticInfo
	{
	public:
		AttrAsOptionalDelegator(
					const IAttributeStaticInfo* slavePtr,
					const iser::IObject* defaultValuePtr);

		// reimplemented (icomp::IAttributeStaticInfo)
		virtual IElementStaticInfo::Ids GetRelatedMetaIds(int metaGroupId, int flags, int flagsMask) const override;

		// reimplemented (iattr::IAttributeMetaInfo)
		virtual QString GetAttributeDescription() const override;
		virtual const iser::IObject* GetAttributeDefaultValue() const override;
		virtual QByteArray GetAttributeTypeId() const override;
		virtual int GetAttributeFlags() const override;

	private:
		const IAttributeStaticInfo& m_slave;
		const iser::IObject* m_defaultValuePtr;
	};

private:
	void CollectSubcomponentReferences(const QByteArray& elementId, const iser::IObject* attributePtr);

	typedef istd::TDelPtr<IAttributeStaticInfo> AttrMetaInfoPtr;
	typedef QMap<const IAttributeStaticInfo*, AttrMetaInfoPtr> AttrReplacers;
	AttrReplacers m_attrReplacers;

	typedef istd::TDelPtr<icomp::CCompositeComponentStaticInfo> ComponentInfoPtr;
	typedef QMap<QByteArray, ComponentInfoPtr> EmbeddedComponentInfos;
	mutable EmbeddedComponentInfos m_embeddedComponentInfos;

	SubcomponentReferences m_subcomponentReferences;

	QString m_description;
	QString m_keywords;

	const icomp::IRegistry& m_registry;
};


} // namespace icomp




