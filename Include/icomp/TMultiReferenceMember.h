// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once

// Standard includes
#include <atomic>

// Qt includes
#include <QtCore/QMutex>

// ACF includes
#include <icomp/TMultiAttributeMember.h>
#include <icomp/CInterfaceManipBase.h>
#include <icomp/CMultiReferenceAttribute.h>


namespace icomp
{


/**
	Pointer to list of referenced component objects.
	Don't use direct this class, use macros \c I_MULTI_REF and \c I_ASSIGN_MULTI_* instead.

	\par Thread-Safety:
	This class uses double-checked locking with std::atomic for thread-safe lazy initialization.
	The pattern is safe because:
	- m_isInitialized is atomic with sequential consistency (default memory order)
	- Once m_isInitialized is true, no further modifications occur to m_components
	- The mutex protects the initialization phase
	- Sequential consistency ensures all writes to m_components are visible to threads
	  that observe m_isInitialized == true
	- The mutex is not held while the components are got from the parent: that can wait for the lock of a composite,
	  whose owner could need this member (lock-order inversion). Components got for an older initialization
	  (see \c Init()) are not stored.
*/
template <class Interface>
class TMultiReferenceMember: public TMultiAttributeMember<CMultiReferenceAttribute>, public CInterfaceManipBase
{
public:
	typedef TMultiAttributeMember<CMultiReferenceAttribute> BaseClass;
	typedef CInterfaceManipBase BaseClass2;
	typedef Interface InterfaceType;

	TMultiReferenceMember();

	void Init(const IComponent* ownerPtr, const IRealAttributeStaticInfo& staticInfo);

	/**
		Check if this reference can be resolved.
		It calls \c EnsureInitialized().
	*/
	bool IsValid() const;

	/**
		Ensure that initlization process is closed.
		Do the same as \c IsValid(), for convinience only (to provide better code clarify).
	*/
	bool EnsureInitialized() const;

	/**
		Access to interface of component at specified index.
		\return	pointer to interface or NULL if there is no associated object at this index.
	*/
	Interface* operator[](int index) const;

protected:
	TMultiReferenceMember(const TMultiReferenceMember& ptr);

private:
	const IComponent* m_definitionComponentPtr;

	struct Component
	{
		IComponentSharedPtr componentPtr;
		Interface* interfacePtr = nullptr;
	};


	typedef QVector<Component> Components;

	/**
		Before \c m_isInitialized is set, it contains the components found so far, if some of them could only be missing
		because another thread is creating them. It is protected by the mutex then.
	*/
	mutable Components m_components;

	mutable std::atomic<bool> m_isInitialized;

	/**
		Incremented by each \c Init(), protected by the mutex.
	*/
	int m_generation;

	mutable QRecursiveMutex m_mutex;
};


// public methods

template <class Interface>
TMultiReferenceMember<Interface>::TMultiReferenceMember()
	:m_definitionComponentPtr(NULL),
	m_isInitialized(false),
	m_generation(0)
{
}


template <class Interface>
void TMultiReferenceMember<Interface>::Init(const IComponent* ownerPtr, const IRealAttributeStaticInfo& staticInfo)
{
	QMutexLocker lock(&m_mutex);

	BaseClass::InitInternal(ownerPtr, staticInfo, &m_definitionComponentPtr);

	// CRITICAL: We reset the initialization flag BEFORE clearing data.
	// This ordering is REQUIRED for thread-safety:
	//
	// If another thread checks m_isInitialized without the lock and sees:
	// - true: The data is still valid (not yet cleared), safe to use
	// - false: Thread will acquire lock and re-initialize, finding cleared state
	//
	// If we cleared data first, another thread might see m_isInitialized==true
	// but access partially cleared or invalid data in m_components.
	//
	// The lock ensures no thread changes the state in EnsureInitialized() during this operation.
	// A thread that is getting the components without the lock does not store them, see m_generation.
	m_isInitialized = false;
	m_components.clear();
	++m_generation;
}


template <class Interface>
bool TMultiReferenceMember<Interface>::IsValid() const
{
	return EnsureInitialized();
}


template <class Interface>
bool TMultiReferenceMember<Interface>::EnsureInitialized() const
{
	while (!m_isInitialized){
		QMutexLocker lock(&m_mutex);

		if (m_isInitialized || (m_definitionComponentPtr == NULL) || !BaseClass::IsValid()){
			break;
		}

		const ICompositeComponent* parentPtr = dynamic_cast<const ICompositeComponent*>(m_definitionComponentPtr->GetParentComponent());
		if (parentPtr == NULL){
			qCritical("Components are is defined, but definition component has no parent");

			break;
		}

		const int attributesCount = BaseClass::GetCount();

		QVector<QByteArray> baseIds(attributesCount);
		QVector<QByteArray> subIds(attributesCount);
		for (int i = 0; i < attributesCount; ++i){
			BaseClass2::SplitId(BaseClass::operator[](i), baseIds[i], subIds[i]);
		}

		const int generation = m_generation;

		Components components = m_components;
		components.resize(attributesCount);

		// Without the mutex: getting the components can wait for the lock of a composite,
		// and the thread that holds it could need this member
		lock.unlock();

		bool isComplete = true;
		for (int i = 0; i < attributesCount; ++i){
			if (components[i].interfacePtr == nullptr){
				components[i].componentPtr = parentPtr->GetSubcomponent(baseIds[i]);
				components[i].interfacePtr = BaseClass2::ExtractInterface<Interface>(components[i].componentPtr.get(), subIds[i]);
			}

			isComplete = isComplete && (components[i].interfacePtr != nullptr);
		}

		// A component can be missing only because another thread is creating it and waits for this one
		const bool isProvisional = !isComplete && parentPtr->IsAccessRestricted();

		lock.relock();

		if (generation != m_generation){
			// The member was initialized again in the meantime, the components belong to the old state
			continue;
		}

		if (m_isInitialized){
			// Another thread (or a recursive call of this one) was faster
			break;
		}

		m_components.swap(components);

		if (isProvisional){
			// The missing components are looked for again at the next access
			return true;
		}

		m_isInitialized = true;
	}

	return m_isInitialized;
}


template <class Interface>
Interface* TMultiReferenceMember<Interface>::operator[](int index) const
{
	Q_ASSERT(index >= 0);

	if (EnsureInitialized()){
		if (!m_isInitialized){
			QMutexLocker lock(&m_mutex);

			return (index < int(m_components.size())) ? m_components.at(index).interfacePtr : nullptr;
		}

		Q_ASSERT(index < int(m_components.size()));

		// A non-const access could detach the shared vector in concurrent readers.
		return m_components.at(index).interfacePtr;
	}

	return NULL;
}


// protected methods

template <class Interface>
TMultiReferenceMember<Interface>::TMultiReferenceMember(const TMultiReferenceMember& ptr)
:	BaseClass(ptr),
	m_definitionComponentPtr(ptr.m_definitionComponentPtr),
	m_isInitialized(false),
	m_generation(0)
{
	// Thread-safe copy: acquire lock on source object before copying
	QMutexLocker lock(&ptr.m_mutex);
	m_components = ptr.m_components;
	m_isInitialized = ptr.m_isInitialized.load();
}


} // namespace icomp


