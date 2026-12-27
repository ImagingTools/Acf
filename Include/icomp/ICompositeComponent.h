// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// ACF includes
#include <icomp/IComponent.h>


namespace icomp
{


/**
	Composite component interface.
	Composite component extends component funtionality providing manangement and access to subcomponents.
	Please note, that \c subId for icomp::IComponent::GetInterface will be associated with subcomponent for composed components.
	\ingroup ComponentConcept
*/
class ICompositeComponent: virtual public IComponent
{
public:
	/**
		Get access to subcomponent using its ID.
	*/
	virtual IComponentSharedPtr GetSubcomponent(const QByteArray& componentId) const = 0;

	/**
		Get access to context of subcomponent using its ID.
		Please note, that this does'n create component instance.
	*/
	virtual IComponentContextSharedPtr GetSubcomponentContext(const QByteArray& componentId) const = 0;

	/**
		Create instance of subcomponent using its ID.
	*/
	virtual IComponentUniquePtr CreateSubcomponent(const QByteArray& componentId) const = 0;

	/**
		Called if subcomponent is removed from memory.
		\param	subcomponentPtr	pointer to component beeing removed. It cannot be NULL.
	*/
	virtual void OnSubcomponentDeleted(const IComponent* subcomponentPtr) = 0;

	/**
		Check if the calling thread can miss a subcomponent that another thread is still creating.
		That thread waits for the calling one (see \c CCompositeLock), so \c GetSubcomponent() cannot wait for it and returns
		no component. The subcomponent can be available later: that it is missing now must not be stored as the final result.
		It is meant to be called after a subcomponent or its interface could not be got.
	*/
	virtual bool IsAccessRestricted() const;
};


// public methods

// reimplemented (icomp::ICompositeComponent)

inline bool ICompositeComponent::IsAccessRestricted() const
{
	return false;
}


} // namespace icomp


