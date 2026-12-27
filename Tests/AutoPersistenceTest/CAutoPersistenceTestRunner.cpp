// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include "CAutoPersistenceTestRunner.h"


// Qt includes
#include <QtCore/QThread>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QLockFile>
#include <QtCore/QTemporaryDir>

// ACF includes
#include <istd/CChangeNotifier.h>
#include <ibase/IRuntimeStatusProvider.h>
#include <icomp/CComponentBase.h>
#include <icomp/TModelCompWrap.h>
#include <icomp/TSimComponentWrap.h>
#include <iprm/CSelectionParam.h>
#include <iprm/CSelectionParamComp.h>
#include <iprm/ISelectionParam.h>
#include <ifile/CAutoPersistenceComp.h>
#include <ifile/CCompactXmlFileReadArchive.h>
#include <ifile/CCompactXmlFileWriteArchive.h>
#include <ifile/CFileNameParamComp.h>
#include <ifile/TXmlFileSerializerComp.h>


namespace
{


/**
	Runtime status of an application, as ibase::CConsoleApplicationComp provides it.
*/
class CRuntimeStatusCompBase: public icomp::CComponentBase, virtual public ibase::IRuntimeStatusProvider
{
public:
	typedef icomp::CComponentBase BaseClass;

	I_BEGIN_COMPONENT(CRuntimeStatusCompBase);
		I_REGISTER_INTERFACE(ibase::IRuntimeStatusProvider);
	I_END_COMPONENT;

	void SetRuntimeStatus(RuntimeStatus status)
	{
		istd::CChangeNotifier notifier(this);
		Q_UNUSED(notifier);

		m_status = status;
	}

	// reimplemented (ibase::IRuntimeStatusProvider)
	virtual RuntimeStatus GetRuntimeStatus() const override
	{
		return m_status;
	}

private:
	RuntimeStatus m_status = RS_NONE;
};

typedef icomp::TModelCompWrap<CRuntimeStatusCompBase> CRuntimeStatusComp;
typedef icomp::TModelCompWrap<ifile::CFileNameParamComp> CFileNameParamModelComp;
typedef ifile::TXmlFileSerializerComp<ifile::CCompactXmlFileReadArchive, ifile::CCompactXmlFileWriteArchive> XmlFileSerializerComp;


/**
	Selection that can be copied for the store in the interval. A simulated component cannot be cloned: it has no composition to create the clone.
*/
class CSelectionParamModelComp: public icomp::TModelCompWrap<iprm::CSelectionParamComp>
{
public:
	// reimplemented (istd::IChangeable)
	virtual istd::IChangeableUniquePtr CloneMe(CompatibilityMode mode = CM_WITHOUT_REFS) const override
	{
		istd::IChangeableUniquePtr clonePtr(new iprm::CSelectionParam);
		if (!clonePtr->CopyFrom(*this, mode)){
			clonePtr.Reset();
		}

		return clonePtr;
	}
};


/**
	Selection with its persistence. It is the session of an application: the file is loaded at its beginning and the object is stored at its end.
*/
class CPersistenceSession
{
public:
	/**
		\param storeInterval	Interval of storing the changed object in seconds. The default one is longer than a test.
	*/
	CPersistenceSession(const QString& filePath, bool hasRuntimeStatus, double storeInterval = 60)
	{
		m_filePathPtr->InitComponent();
		m_filePathPtr->SetPath(filePath);

		m_serializerPtr->InsertMultiAttr("FileExtensions", QString("xml"));
		m_serializerPtr->InitComponent();

		m_selectionPtr->InitComponent();

		m_runtimeStatusPtr->InitComponent();
		m_runtimeStatusPtr->SetRuntimeStatus(ibase::IRuntimeStatusProvider::RS_RUNNING);

		m_persistencePtr->SetRef("Object", m_selectionPtr);
		m_persistencePtr->SetRef("FileLoader", m_serializerPtr);
		m_persistencePtr->SetRef("FilePath", m_filePathPtr);
		m_persistencePtr->SetBoolAttr("RestoreOnBegin", true);
		m_persistencePtr->SetBoolAttr("StoreOnBegin", false);
		m_persistencePtr->SetBoolAttr("StoreOnEnd", true);
		m_persistencePtr->SetDoubleAttr("StoreInterval", storeInterval);
		if (hasRuntimeStatus){
			m_persistencePtr->SetRef("RuntimeStatus", m_runtimeStatusPtr);
		}
		m_persistencePtr->InitComponent();
	}

	~CPersistenceSession()
	{
		m_runtimeStatusPtr->SetRuntimeStatus(ibase::IRuntimeStatusProvider::RS_SHUTDOWN);
	}

	iprm::ISelectionParam& GetSelection()
	{
		return *m_selectionPtr;
	}

	void SetFilePath(const QString& filePath)
	{
		m_filePathPtr->SetPath(filePath);
	}

private:
	// The persistence is destroyed at first, the objects it uses are still alive then:
	icomp::TSimSharedComponentPtr<CFileNameParamModelComp> m_filePathPtr;
	icomp::TSimSharedComponentPtr<XmlFileSerializerComp> m_serializerPtr;
	icomp::TSimSharedComponentPtr<CSelectionParamModelComp> m_selectionPtr;
	icomp::TSimSharedComponentPtr<CRuntimeStatusComp> m_runtimeStatusPtr;
	icomp::TSimSharedComponentPtr<ifile::CAutoPersistenceComp> m_persistencePtr;
};


/**
	The session of an application that only changes the selection.
*/
void StoreSelection(const QString& filePath, int selectedIndex)
{
	CPersistenceSession session(filePath, true);

	session.GetSelection().SetSelectedOptionIndex(selectedIndex);
}


/**
	Get the selection as another application would load it.
*/
int LoadSelection(const QString& filePath)
{
	if (!QFile::exists(filePath)){
		return -2;
	}

	CPersistenceSession session(filePath, true);

	return session.GetSelection().GetSelectedOptionIndex();
}


} // namespace


// private slots

void CAutoPersistenceTestRunner::initTestCase()
{
}


QString CAutoPersistenceTestRunner::CreateTestFilePath(const QString& testName)
{
	QString tempDir = QDir::tempPath();
	QString filePath = tempDir + "/" + testName + "_test.xml";
	
	// Clean up any existing file
	if (QFile::exists(filePath)){
		QFile::remove(filePath);
	}
	
	return filePath;
}


void CAutoPersistenceTestRunner::CleanupTestFile(const QString& filePath)
{
	if (QFile::exists(filePath)){
		QFile::remove(filePath);
	}
	
	// Also cleanup lock file if exists
	QString lockFilePath = filePath + ".lock";
	if (QFile::exists(lockFilePath)){
		QFile::remove(lockFilePath);
	}
}


QByteArray CAutoPersistenceTestRunner::CreateFileContents(iprm::ISelectionParam& selection, const QString& filePath, int selectedIndex)
{
	// Selection is stored on change:
	if (!selection.SetSelectedOptionIndex(selectedIndex)){
		return QByteArray();
	}

	QFile file(filePath);
	if (!file.open(QIODevice::ReadOnly)){
		return QByteArray();
	}

	return file.readAll();
}


bool CAutoPersistenceTestRunner::WriteFileContents(const QString& filePath, const QByteArray& contents, bool replaceFile)
{
	if (contents.isEmpty()){
		return false;
	}

	QString writtenFilePath = replaceFile ? filePath + ".new" : filePath;

	QFile file(writtenFilePath);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)){
		return false;
	}

	if (file.write(contents) != contents.size()){
		return false;
	}

	file.close();

	if (replaceFile){
		QFile::remove(filePath);

		return QFile::rename(writtenFilePath, filePath);
	}

	return true;
}


bool CAutoPersistenceTestRunner::SetSelectionWithoutStore(iprm::ISelectionParam& selection, int selectedIndex)
{
	// Changes marked as CF_NO_UNDO are ignored by the persistence component. The nested change notifications are merged into one:
	static const istd::IChangeable::ChangeSet noUndoChangeSet(istd::IChangeable::CF_NO_UNDO);

	istd::CChangeNotifier notifier(&selection, &noUndoChangeSet);
	Q_UNUSED(notifier);

	return selection.SetSelectedOptionIndex(selectedIndex);
}


int CAutoPersistenceTestRunner::CountDetectedFileChanges(const ilog::IMessageContainer& log) const
{
	int retVal = 0;

	ilog::IMessageContainer::Messages messages = log.GetMessages();
	for (const ilog::IMessageConsumer::MessagePtr& messagePtr : messages){
		if (messagePtr.IsValid() && messagePtr->GetInformationDescription().startsWith("Detected change of file")){
			++retVal;
		}
	}

	return retVal;
}


void CAutoPersistenceTestRunner::RestoreOnBeginStoreOnEndTest()
{
	QSKIP("To be checked");

	QString filePath = CreateTestFilePath("RestoreOnBeginStoreOnEnd");
	
	// First run: Create object, modify it, and let it store on end
	{
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();
		
		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathRestoreStoreEnd");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);
		
		iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionRestoreStoreEnd");
		QVERIFY(selectionPtr != nullptr);
		
		// Set initial value
		selectionPtr->SetSelectedOptionIndex(5);
		QCOMPARE(selectionPtr->GetSelectedOptionIndex(), 5);
		
		// File should not exist yet (StoreOnEnd is enabled but component hasn't destroyed)
	}
	// Component destroyed, should have stored to file
	
	// Wait a bit for async operations to complete
	QThread::msleep(100);
	QCoreApplication::processEvents();
	
	// Verify file was created
	QVERIFY(QFile::exists(filePath));
	
	// Second run: Restore from file
	{
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();
		
		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathRestoreStoreEnd");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);
		
		// Wait for restoration to complete
		QThread::msleep(100);
		QCoreApplication::processEvents();
		
		iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionRestoreStoreEnd");
		QVERIFY(selectionPtr != nullptr);
		
		// Verify value was restored
		QCOMPARE(selectionPtr->GetSelectedOptionIndex(), 5);
	}
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::StoreOnChangeTest()
{
	QSKIP("To be checked");

	QString filePath = CreateTestFilePath("StoreOnChange");
	
	CAutoPersistenceTest test;
	test.EnsureAutoInitComponentsCreated();
	
	ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathStoreOnChange");
	QVERIFY(filePathPtr != nullptr);
	filePathPtr->SetPath(filePath);
	
	iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionStoreOnChange");
	QVERIFY(selectionPtr != nullptr);
	
	// Set initial value - should trigger immediate save
	selectionPtr->SetSelectedOptionIndex(3);
	
	// Wait for save operation to complete
	QThread::msleep(200);
	QCoreApplication::processEvents();
	
	// Verify file was created
	QVERIFY(QFile::exists(filePath));
	
	// Modify value again - should trigger another save
	selectionPtr->SetSelectedOptionIndex(7);
	
	QThread::msleep(200);
	QCoreApplication::processEvents();
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::StoreOnBeginTest()
{
	QSKIP("To be checked");

	QString filePath = CreateTestFilePath("StoreOnBegin");
	
	// Ensure file doesn't exist
	CleanupTestFile(filePath);
	
	CAutoPersistenceTest test;
	
	// Set file path BEFORE initialization
	ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathStoreOnBegin");
	QVERIFY(filePathPtr != nullptr);
	filePathPtr->SetPath(filePath);
	
	// Now initialize components - StoreOnBegin should trigger now
	test.EnsureAutoInitComponentsCreated();
	
	// Wait for store operation to complete
	QThread::msleep(200);
	QCoreApplication::processEvents();
	
	// Verify file was created on begin (since it didn't exist)
	QVERIFY(QFile::exists(filePath));
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::StoreIntervalTest()
{
	QSKIP("To be checked");

	QString filePath = CreateTestFilePath("StoreInterval");
	
	CAutoPersistenceTest test;
	test.EnsureAutoInitComponentsCreated();
	
	ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathStoreInterval");
	QVERIFY(filePathPtr != nullptr);
	filePathPtr->SetPath(filePath);
	
	iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionStoreInterval");
	QVERIFY(selectionPtr != nullptr);
	
	// Set a value - with StoreInterval, it should not save immediately
	selectionPtr->SetSelectedOptionIndex(4);
	
	// Wait less than the interval
	QThread::msleep(500);
	QCoreApplication::processEvents();

	// Now file should exist
	QVERIFY(QFile::exists(filePath));
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::AutoReloadTest()
{
	QSKIP("To be checked");

	QString filePath = CreateTestFilePath("AutoReload");
	
	// First, create a file with some data
	{
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();
		
		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathAutoReload");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);
		
		iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionAutoReload");
		QVERIFY(selectionPtr != nullptr);
		
		selectionPtr->SetSelectedOptionIndex(2);
		
		// Wait for store
		QThread::msleep(200);
		QCoreApplication::processEvents();
	}
	
	QVERIFY(QFile::exists(filePath));
	
	// Create another instance with AutoReload enabled
	{
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();
		
		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathAutoReload");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);
		
		QThread::msleep(200);
		QCoreApplication::processEvents();
		
		iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionAutoReload");
		QVERIFY(selectionPtr != nullptr);
		
		// Verify it was loaded
		QCOMPARE(selectionPtr->GetSelectedOptionIndex(), 2);
		
		// Note: Actually testing auto-reload would require modifying the file externally
		// which is complex in a unit test. This test mainly verifies the component
		// initializes correctly with AutoReload enabled.
	}
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::AutoReloadAfterOwnStoreTest_data()
{
	QTest::addColumn<bool>("fileExistsOnStart");

	QTest::newRow("existing file") << true;
	QTest::newRow("file created by own store") << false;
}


void CAutoPersistenceTestRunner::AutoReloadAfterOwnStoreTest()
{
	QFETCH(bool, fileExistsOnStart);

	// The component stores via a file in the system temp folder, so the target files must be placed elsewhere:
	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());

	QString filePath = tempDir.path() + "/AutoReloadAfterOwnStore_test.xml";
	QString writerFilePath = tempDir.path() + "/AutoReloadAfterOwnStoreWriter_test.xml";

	{
		// Second instance simulates an external application writing the same data format:
		CAutoPersistenceTest writer;
		writer.EnsureAutoInitComponentsCreated();

		ifile::IFileNameParam* writerFilePathPtr = writer.GetInterface<ifile::IFileNameParam>("FilePathAutoReload");
		QVERIFY(writerFilePathPtr != nullptr);
		writerFilePathPtr->SetPath(writerFilePath);

		iprm::ISelectionParam* writerSelectionPtr = writer.GetInterface<iprm::ISelectionParam>("SelectionAutoReload");
		QVERIFY(writerSelectionPtr != nullptr);

		if (fileExistsOnStart){
			QVERIFY(WriteFileContents(filePath, CreateFileContents(*writerSelectionPtr, writerFilePath, 1), false));
		}

		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();

		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathAutoReload");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);

		iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionAutoReload");
		QVERIFY(selectionPtr != nullptr);

		// Each reload of the file is reported by the persistence component:
		ilog::IMessageContainer* logPtr = test.GetInterface<ilog::IMessageContainer>("LogAutoReload");
		QVERIFY(logPtr != nullptr);

		if (fileExistsOnStart){
			QCOMPARE(selectionPtr->GetSelectedOptionIndex(), 1);

			// Rewriting the loaded contents is not a change of the file:
			QFile loadedFile(filePath);
			QVERIFY(loadedFile.open(QIODevice::ReadOnly));
			QByteArray loadedContents = loadedFile.readAll();
			loadedFile.close();

			QVERIFY(WriteFileContents(filePath, loadedContents, false));
			QTest::qWait(500);
			QCOMPARE(CountDetectedFileChanges(*logPtr), 0);
		}

		// Own store replaces (or creates) the watched file:
		QVERIFY(selectionPtr->SetSelectedOptionIndex(2));
		QVERIFY(QFile::exists(filePath));

		// The own store must not be reloaded. The object is changed without store, so such a reload would reset it to the stored value:
		QVERIFY(SetSelectionWithoutStore(*selectionPtr, 4));
		QTest::qWait(500);
		QCOMPARE(selectionPtr->GetSelectedOptionIndex(), 4);
		QCOMPARE(CountDetectedFileChanges(*logPtr), 0);

		// External in-place modification after own store must be reloaded:
		QVERIFY(WriteFileContents(filePath, CreateFileContents(*writerSelectionPtr, writerFilePath, 5), false));
		QTRY_COMPARE_WITH_TIMEOUT(selectionPtr->GetSelectedOptionIndex(), 5, 5000);
		QVERIFY(CountDetectedFileChanges(*logPtr) > 0);

		// Second external modification, this time by replacing the file:
		QVERIFY(WriteFileContents(filePath, CreateFileContents(*writerSelectionPtr, writerFilePath, 7), true));
		QTRY_COMPARE_WITH_TIMEOUT(selectionPtr->GetSelectedOptionIndex(), 7, 5000);

		// Let the pending notifications of the external modifications be processed, before the messages are reset:
		QTest::qWait(500);
		logPtr->ClearMessages();

		// Own store again, the following external modification must not be swallowed:
		QVERIFY(selectionPtr->SetSelectedOptionIndex(3));
		QVERIFY(SetSelectionWithoutStore(*selectionPtr, 6));
		QTest::qWait(500);
		QCOMPARE(selectionPtr->GetSelectedOptionIndex(), 6);
		QCOMPARE(CountDetectedFileChanges(*logPtr), 0);

		QVERIFY(WriteFileContents(filePath, CreateFileContents(*writerSelectionPtr, writerFilePath, 9), false));
		QTRY_COMPARE_WITH_TIMEOUT(selectionPtr->GetSelectedOptionIndex(), 9, 5000);
	}
}


void CAutoPersistenceTestRunner::LockingTest()
{
	QSKIP("To be checked");

	QString filePath = CreateTestFilePath("Locking");
	
	// Test with lock file attributes enabled
	CAutoPersistenceTest test;
	test.EnsureAutoInitComponentsCreated();
	
	ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathLocking");
	QVERIFY(filePathPtr != nullptr);
	filePathPtr->SetPath(filePath);
	
	iprm::ISelectionParam* selectionPtr = test.GetInterface<iprm::ISelectionParam>("SelectionLocking");
	QVERIFY(selectionPtr != nullptr);
	
	// Set value and trigger save
	selectionPtr->SetSelectedOptionIndex(8);
	
	QThread::msleep(200);
	QCoreApplication::processEvents();
	
	// Verify file was created
	QVERIFY(QFile::exists(filePath));
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::AddStoreOnEndRows()
{
	QTest::addColumn<bool>("hasRuntimeStatus");

	QTest::newRow("shutdown status") << true;
	QTest::newRow("component destroyed") << false;
}


void CAutoPersistenceTestRunner::StoreOnEndUnchangedObjectTest_data()
{
	AddStoreOnEndRows();
}


void CAutoPersistenceTestRunner::StoreOnEndUnchangedObjectTest()
{
	QFETCH(bool, hasRuntimeStatus);

	// The component stores via a file in the system temp folder, so the target files must be placed elsewhere:
	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());

	QString filePath = tempDir.path() + "/StoreOnEndUnchangedObject_test.xml";
	StoreSelection(filePath, 1);
	QCOMPARE(LoadSelection(filePath), 1);

	// Loaded and not changed, while another application changes the file:
	{
		CPersistenceSession session(filePath, hasRuntimeStatus);
		QCOMPARE(session.GetSelection().GetSelectedOptionIndex(), 1);

		StoreSelection(filePath, 2);
	}

	QCOMPARE(LoadSelection(filePath), 2);

	// Stored by the component itself and not changed since then:
	{
		CPersistenceSession session(filePath, hasRuntimeStatus, 0.05);
		QVERIFY(session.GetSelection().SetSelectedOptionIndex(3));
		QTRY_COMPARE_WITH_TIMEOUT(LoadSelection(filePath), 3, 5000);

		StoreSelection(filePath, 4);
	}

	QCOMPARE(LoadSelection(filePath), 4);
}


void CAutoPersistenceTestRunner::StoreOnEndChangedObjectTest_data()
{
	AddStoreOnEndRows();
}


void CAutoPersistenceTestRunner::StoreOnEndChangedObjectTest()
{
	QFETCH(bool, hasRuntimeStatus);

	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());

	QString filePath = tempDir.path() + "/StoreOnEndChangedObject_test.xml";
	StoreSelection(filePath, 1);

	{
		CPersistenceSession session(filePath, hasRuntimeStatus);
		QVERIFY(session.GetSelection().SetSelectedOptionIndex(2));
		QCOMPARE(LoadSelection(filePath), 1);
	}

	QCOMPARE(LoadSelection(filePath), 2);

	// A change that is ignored by the store in the interval must not be lost:
	{
		CPersistenceSession session(filePath, hasRuntimeStatus, 0.05);
		QVERIFY(SetSelectionWithoutStore(session.GetSelection(), 3));
		QTest::qWait(300);
		QCOMPARE(LoadSelection(filePath), 2);
	}

	QCOMPARE(LoadSelection(filePath), 3);
}


void CAutoPersistenceTestRunner::StoreOnEndMissingFileTest_data()
{
	AddStoreOnEndRows();
}


void CAutoPersistenceTestRunner::StoreOnEndMissingFileTest()
{
	QFETCH(bool, hasRuntimeStatus);

	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());

	QString filePath = tempDir.path() + "/StoreOnEndMissingFile_test.xml";
	QString otherFilePath = tempDir.path() + "/StoreOnEndMissingFileOther_test.xml";

	// Never stored:
	{
		CPersistenceSession session(filePath, hasRuntimeStatus);
	}

	QVERIFY(QFile::exists(filePath));

	// Removed after it was loaded:
	StoreSelection(filePath, 1);
	{
		CPersistenceSession session(filePath, hasRuntimeStatus);
		QVERIFY(QFile::remove(filePath));
	}

	QCOMPARE(LoadSelection(filePath), 1);

	// Loaded from another file:
	StoreSelection(otherFilePath, 2);
	{
		CPersistenceSession session(filePath, hasRuntimeStatus);
		session.SetFilePath(otherFilePath);
		QCOMPARE(session.GetSelection().GetSelectedOptionIndex(), 1);
	}

	QCOMPARE(LoadSelection(otherFilePath), 1);
}


void CAutoPersistenceTestRunner::StoreOnEndAfterFailedStoreTest_data()
{
	AddStoreOnEndRows();
}


void CAutoPersistenceTestRunner::StoreOnEndAfterFailedStoreTest()
{
	QFETCH(bool, hasRuntimeStatus);

	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());

	QString filePath = tempDir.path() + "/StoreOnEndAfterFailedStore_test.xml";
	StoreSelection(filePath, 1);

	{
		CPersistenceSession session(filePath, hasRuntimeStatus, 0.05);

		// The file is locked by another application, when the changed object is to be stored in the interval:
		QLockFile lockFile(filePath + ".lock");
		QVERIFY(lockFile.tryLock());
		QVERIFY(session.GetSelection().SetSelectedOptionIndex(2));
		QTest::qWait(300);
		QCOMPARE(LoadSelection(filePath), 1);
		lockFile.unlock();
	}

	QCOMPARE(LoadSelection(filePath), 2);
}


void CAutoPersistenceTestRunner::cleanupTestCase()
{
}


I_ADD_TEST(CAutoPersistenceTestRunner);
