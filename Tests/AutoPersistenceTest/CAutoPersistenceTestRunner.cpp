// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include "CAutoPersistenceTestRunner.h"


// Qt includes
#include <QtCore/QThread>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QTemporaryDir>
#include <QtCore/QRegularExpression>

// ACF includes
#include <istd/CChangeNotifier.h>
#include <iprm/ISelectionParam.h>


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
	
	QVERIFY(!QFile::exists(filePath));

	// The file is stored by the timer (the interval is 1 s) in a worker thread:
	QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(filePath), 5000);

	// No temporary file of the store is left:
	QTRY_COMPARE_WITH_TIMEOUT(QDir::temp().entryList(QStringList() << "StoreInterval_test.*.tmp*", QDir::Files), QStringList(), 5000);
	
	CleanupTestFile(filePath);
}


void CAutoPersistenceTestRunner::AutoReloadTest()
{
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


void CAutoPersistenceTestRunner::RelativePathTest()
{
	// The file is in a folder other than the folder of the temporary files. A path relative to the file must be relative
	// to its folder: stored relative to the folder of the temporary files, it moves at every store and load.
	QTemporaryDir rootDir;
	QVERIFY(rootDir.isValid());

	const QString basePath = rootDir.path() + "/Company";
	const QString settingsFolderPath = basePath + "/Product/Server";
	const QString filePath = settingsFolderPath + "/Settings.xml";
	const QString folderPath = basePath + "/Backups";
	QVERIFY(QDir().mkpath(settingsFolderPath));

	const QString expectedStoredPath = QDir(settingsFolderPath).relativeFilePath(folderPath);

	for (int cycle = 0; cycle < 3; ++cycle){
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();

		ifile::IFileNameParam* basePathPtr = test.GetInterface<ifile::IFileNameParam>("RelativePathBase");
		QVERIFY(basePathPtr != nullptr);
		basePathPtr->SetPath(basePath);

		ifile::IFileNameParam* folderPathPtr = test.GetInterface<ifile::IFileNameParam>("RelativePathParam");
		QVERIFY(folderPathPtr != nullptr);

		// The file is loaded, if it exists:
		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathRelativePath");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);

		if (cycle == 0){
			folderPathPtr->SetPath(folderPath);
		}
		else{
			QCOMPARE(folderPathPtr->GetPath(), folderPath);

			// Stored again by a change there and back:
			folderPathPtr->SetPath(basePath + "/Other");
			folderPathPtr->SetPath(folderPath);
		}

		QCOMPARE(ReadStoredPath(filePath), expectedStoredPath);
		QCOMPARE(FindOtherFiles(filePath), QStringList());
	}
}


void CAutoPersistenceTestRunner::StoreInTempFolderTest()
{
	// The file is in the folder of the temporary files: the store must not remove it (a temporary file of the same name
	// in the same folder would be the file itself).
	QString filePath = CreateTestFilePath("StoreInTempFolder");

	{
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();

		ifile::IFileNameParam* basePathPtr = test.GetInterface<ifile::IFileNameParam>("RelativePathBase");
		QVERIFY(basePathPtr != nullptr);
		basePathPtr->SetPath(QDir::tempPath());

		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathRelativePath");
		QVERIFY(filePathPtr != nullptr);
		filePathPtr->SetPath(filePath);

		ifile::IFileNameParam* folderPathPtr = test.GetInterface<ifile::IFileNameParam>("RelativePathParam");
		QVERIFY(folderPathPtr != nullptr);

		folderPathPtr->SetPath(QDir::tempPath() + "/First");
		QVERIFY(QFile::exists(filePath));

		folderPathPtr->SetPath(QDir::tempPath() + "/Second");
		QVERIFY(QFile::exists(filePath));
	}

	{
		CAutoPersistenceTest test;
		test.EnsureAutoInitComponentsCreated();

		ifile::IFileNameParam* basePathPtr = test.GetInterface<ifile::IFileNameParam>("RelativePathBase");
		QVERIFY(basePathPtr != nullptr);
		basePathPtr->SetPath(QDir::tempPath());

		ifile::IFileNameParam* filePathPtr = test.GetInterface<ifile::IFileNameParam>("FilePathRelativePath");
		filePathPtr->SetPath(filePath);

		ifile::IFileNameParam* folderPathPtr = test.GetInterface<ifile::IFileNameParam>("RelativePathParam");
		QCOMPARE(folderPathPtr->GetPath(), QDir::tempPath() + "/Second");
	}

	CleanupTestFile(filePath);
}


QString CAutoPersistenceTestRunner::ReadStoredPath(const QString& filePath)
{
	QFile file(filePath);
	if (!file.open(QIODevice::ReadOnly)){
		return QString();
	}

	const QString contents = QString::fromUtf8(file.readAll());

	// The path as an attribute or as an element, depending on the format of the archive:
	const QRegularExpression pathExpression(R"re(Path(?:="([^"]*)"|>([^<]*)<))re");
	const QRegularExpressionMatch match = pathExpression.match(contents);
	if (!match.hasMatch()){
		return QString();
	}

	return (match.captured(1).isEmpty() ? match.captured(2) : match.captured(1)).trimmed();
}


QStringList CAutoPersistenceTestRunner::FindOtherFiles(const QString& filePath)
{
	const QFileInfo fileInfo(filePath);

	QStringList retVal = fileInfo.absoluteDir().entryList(QDir::Files);
	retVal.removeAll(fileInfo.fileName());
	retVal.removeAll(fileInfo.fileName() + ".lock");

	return retVal;
}


void CAutoPersistenceTestRunner::cleanupTestCase()
{
}


I_ADD_TEST(CAutoPersistenceTestRunner);
