// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <idoc/CDocumentStateComparator.h>


// ACF includes
#include <iser/CMemoryReadArchive.h>
#include <iser/CMemoryWriteArchive.h>
#include <istd/CChangeNotifier.h>


namespace idoc
{


CDocumentStateComparator::CDocumentStateComparator()
:	m_versionInfoPtr(NULL),
	m_stateChangedFlag(DCF_UNKNOWN),
	m_isStateChangedFlagValid(false)
{
}


// reimplemented (idoc::IDocumentStateComparator)

bool CDocumentStateComparator::HasStoredDocumentState() const
{
	return !m_storedStateData.isEmpty();
}


bool CDocumentStateComparator::StoreDocumentState()
{
	istd::CChangeNotifier notifier(this);
	Q_UNUSED(notifier);

	iser::ISerializable* objectPtr = GetObservedObject();
	m_storedStateData = (objectPtr != NULL)? SerializeDocument(*objectPtr): QByteArray();

	m_stateChangedFlag = HasStoredDocumentState()? DCF_EQUAL: DCF_UNKNOWN;
	m_isStateChangedFlagValid = true;

	return HasStoredDocumentState();
}


bool CDocumentStateComparator::RestoreDocumentState()
{
	if (HasStoredDocumentState()){
		iser::CMemoryReadArchive restoreArchive(m_storedStateData.constData(), int(m_storedStateData.size()));
		istd::CChangeNotifier notifier(this);
		Q_UNUSED(notifier);

		iser::ISerializable* objectPtr = GetObservedObject();
		if (objectPtr != NULL && objectPtr->Serialize(restoreArchive)){
			m_stateChangedFlag = DCF_EQUAL;
			m_isStateChangedFlagValid = true;

			return true;
		}

		m_stateChangedFlag = DCF_UNKNOWN;
		m_isStateChangedFlagValid = true;
	}

	return false;
}


CDocumentStateComparator::DocumentChangeFlag CDocumentStateComparator::GetDocumentChangeFlag() const
{
	if (!m_isStateChangedFlagValid){
		m_stateChangedFlag = CompareWithStoredState();
		m_isStateChangedFlagValid = true;
	}

	return m_stateChangedFlag;
}


// reimplemented (imod::IObserver)

bool CDocumentStateComparator::OnModelAttached(imod::IModel* modelPtr, istd::IChangeable::ChangeSet& changeMask)
{
	if (BaseClass::OnModelAttached(modelPtr, changeMask)){
		ResetStoredState();

		return true;
	}

	return false;
}


bool CDocumentStateComparator::OnModelDetached(imod::IModel* modelPtr)
{
	if (BaseClass::OnModelDetached(modelPtr)){
		ResetStoredState();

		return true;
	}

	return false;
}


// protected methods

void CDocumentStateComparator::AfterUpdate(imod::IModel* modelPtr, const istd::IChangeable::ChangeSet& changeSet)
{
	m_isStateChangedFlagValid = false;
	BaseClass::AfterUpdate(modelPtr, changeSet);
}


iser::ISerializable* CDocumentStateComparator::CastFromModel(imod::IModel* modelPtr) const
{
	return dynamic_cast<iser::ISerializable*>(modelPtr);
}


void CDocumentStateComparator::SetVersionInfo(const iser::IVersionInfo* versionInfoPtr)
{
	if (m_versionInfoPtr == versionInfoPtr){
		return;
	}

	m_versionInfoPtr = versionInfoPtr;

	ResetStoredState();
}


const iser::IVersionInfo* CDocumentStateComparator::GetVersionInfo() const
{
	return m_versionInfoPtr;
}


bool CDocumentStateComparator::SetStoredDocumentState(const QByteArray& documentData)
{
	istd::CChangeNotifier notifier(this);
	Q_UNUSED(notifier);

	m_storedStateData = documentData;

	m_stateChangedFlag = CompareWithStoredState();
	m_isStateChangedFlagValid = true;

	return HasStoredDocumentState();
}


const QByteArray& CDocumentStateComparator::GetStoredDocumentState() const
{
	return m_storedStateData;
}


// private methods

QByteArray CDocumentStateComparator::SerializeDocument(iser::ISerializable& document) const
{
	iser::CMemoryWriteArchive archive(m_versionInfoPtr);
	if (!document.Serialize(archive)){
		return QByteArray();
	}

	return QByteArray(static_cast<const char*>(archive.GetBuffer()), archive.GetBufferSize());
}


CDocumentStateComparator::DocumentChangeFlag CDocumentStateComparator::CompareWithStoredState() const
{
	if (!HasStoredDocumentState()){
		return DCF_UNKNOWN;
	}

	iser::ISerializable* serializablePtr = GetObservedObject();
	if (serializablePtr == NULL){
		return DCF_UNKNOWN;
	}

	const QByteArray documentData = SerializeDocument(*serializablePtr);
	if (documentData.isEmpty()){
		return DCF_UNKNOWN;
	}

	return (documentData != m_storedStateData)? DCF_DIFFERENT: DCF_EQUAL;
}


void CDocumentStateComparator::ResetStoredState()
{
	m_storedStateData.clear();
	m_stateChangedFlag = DCF_UNKNOWN;
	m_isStateChangedFlagValid = false;
}


} // namespace idoc
