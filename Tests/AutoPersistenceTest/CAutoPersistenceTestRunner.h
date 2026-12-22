// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtCore/QFile>
#include <QtTest/QtTest>

// ACF includes
#include <ilog/IMessageContainer.h>
#include <iprm/ISelectionParam.h>
#include <ifile/IFileNameParam.h>
#include <itest/CStandardTestExecutor.h>
#include <GeneratedFiles/AutoPersistenceTest/CAutoPersistenceTest.h>

class CAutoPersistenceTestRunner: public QObject
{
	Q_OBJECT
private slots:
	void initTestCase();

	void RestoreOnBeginStoreOnEndTest();
	void StoreOnChangeTest();
	void StoreOnBeginTest();
	void StoreIntervalTest();
	void AutoReloadTest();
	void AutoReloadAfterOwnStoreTest_data();
	void AutoReloadAfterOwnStoreTest();
	void LockingTest();
	void RelativePathTest();
	void StoreInTempFolderTest();

	void cleanupTestCase();

private:
	QString CreateTestFilePath(const QString& testName);

	/**
		Path stored in the file by a ifile::CRelativeFileNameParamComp (relative to the folder of the file).
	*/
	static QString ReadStoredPath(const QString& filePath);

	/**
		Files in the folder except the file and its lock, e.g. temporary files of a store left behind.
	*/
	static QStringList FindOtherFiles(const QString& filePath);
	void CleanupTestFile(const QString& filePath);

	/**
		Let the selection be stored by its own persistence component and return the contents of the stored file.
	*/
	QByteArray CreateFileContents(iprm::ISelectionParam& selection, const QString& filePath, int selectedIndex);

	/**
		Write file as some other application would do it: in-place or by replacing the file.
	*/
	bool WriteFileContents(const QString& filePath, const QByteArray& contents, bool replaceFile);

	/**
		Change the selection without triggering the store of its persistence component.
		The object differs from the stored file then, so an unwanted reload of the file becomes visible.
	*/
	bool SetSelectionWithoutStore(iprm::ISelectionParam& selection, int selectedIndex);

	/**
		Count the messages of the persistence component reporting a detected (external) change of the watched file.
	*/
	int CountDetectedFileChanges(const ilog::IMessageContainer& log) const;
};

