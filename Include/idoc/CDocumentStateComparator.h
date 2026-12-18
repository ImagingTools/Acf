// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QByteArray>

// ACF includes
#include <iser/ISerializable.h>
#include <iser/IVersionInfo.h>
#include <imod/TSingleModelObserverBase.h>
#include <idoc/IDocumentStateComparator.h>


namespace idoc
{


/**
	Implementation of IDocumentStateComparator for serializable document models.
*/
class CDocumentStateComparator:
			public imod::TSingleModelObserverBase<iser::ISerializable>,
			virtual public IDocumentStateComparator
{
public:
	typedef imod::TSingleModelObserverBase<iser::ISerializable> BaseClass;

	CDocumentStateComparator();

	// reimplemented (idoc::IDocumentStateComparator)
	virtual bool HasStoredDocumentState() const override;
	virtual bool StoreDocumentState() override;
	virtual bool RestoreDocumentState() override;
	virtual DocumentChangeFlag GetDocumentChangeFlag() const override;

	// reimplemented (imod::IObserver)
	virtual bool OnModelAttached(imod::IModel* modelPtr, istd::IChangeable::ChangeSet& changeMask) override;
	virtual bool OnModelDetached(imod::IModel* modelPtr) override;

protected:
	virtual void AfterUpdate(imod::IModel* modelPtr, const istd::IChangeable::ChangeSet& changeSet) override;

	// reimplemented (imod::TSingleModelObserverBase<iser::ISerializable>)
	virtual iser::ISerializable* CastFromModel(imod::IModel* modelPtr) const override;

	/**
		Set version information used to create internal memory archives.
		Without version information all version dependent data will be skipped during serialization.
		\note It resets the stored document state.
	*/
	void SetVersionInfo(const iser::IVersionInfo* versionInfoPtr);

	/**
		Get version information used to create internal memory archives.
	*/
	const iser::IVersionInfo* GetVersionInfo() const;

	/**
		Explicitly set the stored document state instead of storing the observed document.
		It can be used e.g. to set the state of the document as it was saved before, without loading it into a document.
		\param documentData	the document serialized to a iser::CMemoryWriteArchive, with its header and with the
								version information returned by GetVersionInfo(), as the comparator stores it.
		If a document is observed, the change flag is set by comparing it with the new stored state,
		otherwise it is DCF_UNKNOWN.
		\return true if the state was stored, i.e. the data is not empty.
	*/
	bool SetStoredDocumentState(const QByteArray& documentData);

	/**
		Get the stored document state, serialized as described in SetStoredDocumentState().
		It can be used e.g. to keep the state without serializing the document again.
		\return the stored state, or an empty array if there is none.
	*/
	const QByteArray& GetStoredDocumentState() const;

private:
	/**
		Serialize the given object into a memory archive with the version information of the comparator.
		\return the data of the archive, or an empty array if the serialization failed.
	*/
	QByteArray SerializeDocument(iser::ISerializable& document) const;

	/**
		Compare the observed document with the stored state.
		\return DCF_UNKNOWN if there is no stored state, no observed document or it cannot be serialized.
	*/
	DocumentChangeFlag CompareWithStoredState() const;

	/**
		Remove the stored document state and invalidate the change flag.
	*/
	void ResetStoredState();

	const iser::IVersionInfo* m_versionInfoPtr;
	QByteArray m_storedStateData;
	mutable DocumentChangeFlag m_stateChangedFlag;
	mutable bool m_isStateChangedFlagValid;
};


} // namespace idoc
