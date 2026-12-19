// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// STL includes
#include <optional>

// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>

// ACF includes
#include <istd/CChangeNotifier.h>
#include <iser/CArchiveTag.h>
#include <iser/IArchive.h>
#include <iser/ISerializable.h>
#include <iser/IVersionInfo.h>
#include <imod/CSingleModelObserverBase.h>
#include <imod/TModelWrap.h>
#include <idoc/ITextDocument.h>
#include <idoc/IUndoManager.h>
#include <idoc/IDocumentTemplate.h>
#include <idoc/CDocumentStateComparator.h>
#include <itest/CStandardTestExecutor.h>
#include <GeneratedFiles/DocumentManagementComponentTest/CDocumentManagementComponentTest.h>

class CIdocCompTest: public QObject
{
	Q_OBJECT
private slots:
	void initTestCase();

	// Tests for CTextDocumentComp
	void testTextDocumentCreation();
	void testTextDocumentGetSet();
	void testTextDocumentDefaultText();
	void testTextDocumentSerialization();

	// Tests for CSerializedUndoManagerComp
	void testUndoManagerCreation();
	void testUndoManagerUndoRedo();
	void testUndoManagerMultipleSteps();
	void testUndoManagerMaxBufferSize();
	void testUndoManagerReset();
	void testUndoManagerStateComparison();
	void testUndoManagerObserverSeesChangedDocumentState();
	void testUndoManagerVersionDependentDocument();

	// Tests for CDocumentStateComparator::SetStoredDocumentState
	void testSetStoredDocumentStateEqual();
	void testSetStoredDocumentStateDifferent();
	void testSetStoredDocumentStateWithoutObservedDocument();
	void testSetStoredDocumentStateInvalidData();
	void testSetStoredDocumentStateObserverNotification();
	void testGetStoredDocumentState();
	void testStoredDocumentStateTransfer();
	void testStoredDocumentStateVersionInfo();

	// Tests for CSingleDocumentTemplateComp
	void testDocumentTemplateCreation();
	void testDocumentTemplateCreateDocument();
	void testDocumentTemplateAttributes();

	void cleanupTestCase();

private:
	class CDocumentStateObserver: public imod::CSingleModelObserverBase
	{
	public:
		CDocumentStateObserver()
			: m_documentChangeFlag(idoc::IDocumentStateComparator::DCF_UNKNOWN)
		{
		}

		idoc::IDocumentStateComparator::DocumentChangeFlag GetDocumentChangeFlag() const
		{
			return m_documentChangeFlag;
		}

		// Sets the document change flag expected to be seen while handling the next
		// model update notification. The check is performed directly inside OnUpdate(),
		// so it verifies the state as observed at notification time, not afterwards.
		void SetExpectedDocumentChangeFlag(idoc::IDocumentStateComparator::DocumentChangeFlag expectedFlag)
		{
			m_expectedDocumentChangeFlag = expectedFlag;
		}

	protected:
		virtual void OnUpdate(const istd::IChangeable::ChangeSet& /*changeSet*/) override
		{
			idoc::IDocumentStateComparator* comparator = dynamic_cast<idoc::IDocumentStateComparator*>(GetObservedModel());
			QVERIFY(comparator != nullptr);

			m_documentChangeFlag = comparator->GetDocumentChangeFlag();

			if (m_expectedDocumentChangeFlag.has_value()){
				QCOMPARE(m_documentChangeFlag, *m_expectedDocumentChangeFlag);
			}
		}

	private:
		idoc::IDocumentStateComparator::DocumentChangeFlag m_documentChangeFlag;
		std::optional<idoc::IDocumentStateComparator::DocumentChangeFlag> m_expectedDocumentChangeFlag;
	};

	// Serializable fixture containing a data field which is only serialized if the archive
	// provides the user version information configured at the undo manager.
	class CVersionDependentDocument: public virtual iser::ISerializable
	{
	public:
		enum{
			VersionedValueVersion = 2
		};

		CVersionDependentDocument()
			: m_versionedValue(0)
		{
		}

		int GetVersionedValue() const
		{
			return m_versionedValue;
		}

		void SetVersionedValue(int value)
		{
			if (m_versionedValue != value){
				istd::CChangeNotifier notifier(this);
				Q_UNUSED(notifier);

				m_versionedValue = value;
			}
		}

		// reimplemented (iser::ISerializable)
		virtual bool Serialize(iser::IArchive& archive) override
		{
			static iser::CArchiveTag versionedValueTag("VersionedValue", "Version dependent value", iser::CArchiveTag::TT_LEAF);

			quint32 versionNumber = 0;
			if (		!archive.GetVersionInfo().GetVersionNumber(iser::IVersionInfo::UserVersionId, versionNumber) ||
						(versionNumber < VersionedValueVersion)){
				return true;
			}

			bool retVal = archive.BeginTag(versionedValueTag);
			retVal = retVal && archive.Process(m_versionedValue);
			retVal = retVal && archive.EndTag(versionedValueTag);

			return retVal;
		}

	private:
		int m_versionedValue;
	};

	typedef imod::TModelWrap<CVersionDependentDocument> VersionDependentDocumentModel;

	// Version information providing only the user version.
	class CUserVersionInfo: virtual public iser::IVersionInfo
	{
	public:
		explicit CUserVersionInfo(quint32 userVersion)
			: m_userVersion(userVersion)
		{
		}

		// reimplemented (iser::IVersionInfo)
		virtual VersionIds GetVersionIds() const override
		{
			return VersionIds({UserVersionId});
		}

		virtual bool GetVersionNumber(int versionId, quint32& result) const override
		{
			result = (versionId == UserVersionId)? m_userVersion: quint32(UnknownVersion);

			return (versionId == UserVersionId);
		}

		virtual QString GetVersionIdDescription(int versionId) const override
		{
			return (versionId == UserVersionId)? QStringLiteral("User Version"): QString();
		}

		virtual QString GetEncodedVersionName(int /*versionId*/, quint32 versionNumber) const override
		{
			return QString::number(versionNumber);
		}

	private:
		quint32 m_userVersion;
	};

	// Simple serializable fixture with a single value. Serialization can be forced to fail.
	class CValueDocument: public virtual iser::ISerializable
	{
	public:
		explicit CValueDocument(int value = 0)
			: m_value(value),
			m_isSerializationFailing(false)
		{
		}

		int GetValue() const
		{
			return m_value;
		}

		void SetValue(int value)
		{
			if (m_value != value){
				istd::CChangeNotifier notifier(this);
				Q_UNUSED(notifier);

				m_value = value;
			}
		}

		void SetSerializationFailing(bool isFailing)
		{
			m_isSerializationFailing = isFailing;
		}

		// reimplemented (iser::ISerializable)
		virtual bool Serialize(iser::IArchive& archive) override
		{
			static iser::CArchiveTag valueTag("Value", "Document value", iser::CArchiveTag::TT_LEAF);

			if (m_isSerializationFailing){
				return false;
			}

			bool retVal = archive.BeginTag(valueTag);
			retVal = retVal && archive.Process(m_value);
			retVal = retVal && archive.EndTag(valueTag);

			return retVal;
		}

	private:
		int m_value;
		bool m_isSerializationFailing;
	};

	typedef imod::TModelWrap<CValueDocument> ValueDocumentModel;

	// Exposes the protected API of CDocumentStateComparator for testing.
	class CTestDocumentStateComparator: public idoc::CDocumentStateComparator
	{
	public:
		using idoc::CDocumentStateComparator::SetStoredDocumentState;
		using idoc::CDocumentStateComparator::GetStoredDocumentState;
		using idoc::CDocumentStateComparator::SetVersionInfo;
	};

	typedef imod::TModelWrap<CTestDocumentStateComparator> TestDocumentStateComparatorModel;

	/**
		Data of a value document as the comparator stores it: serialized to a memory archive without version information.
	*/
	static QByteArray CreateValueDocumentData(int value);
	/**
		Data of the document as a comparator with the given version information stores it.
	*/
	static QByteArray CreateDocumentData(iser::ISerializable& document, const iser::IVersionInfo* versionInfoPtr);

	std::shared_ptr<CDocumentManagementComponentTest> m_testInstanceCompPtr;

	idoc::ITextDocument* m_textDocumentPtr = nullptr;
	idoc::ITextDocument* m_textDocumentWithDefaultPtr = nullptr;
	idoc::IUndoManager* m_undoManagerPtr = nullptr;
	idoc::IUndoManager* m_undoManagerSmallBufferPtr = nullptr;
	idoc::IUndoManager* m_undoManagerWithVersionInfoPtr = nullptr;
	idoc::IDocumentTemplate* m_documentTemplatePtr = nullptr;
};
