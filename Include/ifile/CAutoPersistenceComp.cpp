// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <ifile/CAutoPersistenceComp.h>


// Qt includes
#include <QtCore/QtGlobal>
#include <QtCore/QCoreApplication>
#if QT_VERSION >= 0x050000
#include <QtConcurrent/QtConcurrent>
#include <QtCore/QStandardPaths>
#else
#include <QtGui/QDesktopServices>
#include <QtCore>
#endif
#include <QtCore/QTemporaryDir>
#include <QtCore/QCryptographicHash>
#include <QtCore/QThread>
#include <QtCore/QUuid>

#ifdef Q_OS_WIN
	#include <windows.h>
#else
	#include <cstdio>
#endif

// ACF includes
#include <istd/CSystem.h>
#include <ifile/IFileNameParam.h>


namespace ifile
{


namespace
{


/**
	Path of a temporary file for the store of the file: in its folder, with its extension. The serialization sees the
	temporary file as the current file, so the paths stored relative to the document (e.g. ifile::CRelativeFileNameParamComp)
	have to be relative to the folder of the file itself. The file can be replaced by the temporary file without a copy,
	since both are on the same volume.
*/
QString CreateTemporaryFilePath(const QString& filePath)
{
	const QFileInfo fileInfo(filePath);
	const QString uniqueId = QUuid::createUuid().toString(QUuid::Id128).left(8);

	QString fileName = fileInfo.completeBaseName() + "." + uniqueId + ".tmp";
	const QString suffix = fileInfo.suffix();
	if (!suffix.isEmpty()){
		fileName += "." + suffix;
	}

	return fileInfo.absoluteDir().filePath(fileName);
}


/**
	Replace the file by the temporary file at once: a reader sees either the old or the new file, never none or a part.
	A reader of the file can hold it open shortly, so the replacement is tried a few times.
*/
bool ReplaceFile(const QString& temporaryFilePath, const QString& filePath)
{
	const int attemptsCount = 10;
	for (int attempt = 0; attempt < attemptsCount; ++attempt){
		if (attempt > 0){
			QThread::msleep(50);
		}

#ifdef Q_OS_WIN
		const std::wstring sourcePath = QDir::toNativeSeparators(temporaryFilePath).toStdWString();
		const std::wstring targetPath = QDir::toNativeSeparators(filePath).toStdWString();
		if (::MoveFileExW(sourcePath.c_str(), targetPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0){
			return true;
		}
#else
		if (std::rename(QFile::encodeName(temporaryFilePath).constData(), QFile::encodeName(filePath).constData()) == 0){
			return true;
		}
#endif
	}

	return false;
}


} // namespace


// public methods

CAutoPersistenceComp::CAutoPersistenceComp()
:	m_isObjectChanged(false),
	m_isLoadedFromFile(false),
	m_activeStoreCount(0),
	m_isFileWatchingActive(false),
	m_isFileCheckActive(false)
{
}


// protected methods

void CAutoPersistenceComp::SaveObjectSnapshot()
{
	if (!m_objectShadowPtr.IsValid()){
		return;
	}

	iser::ISerializable* serializablePtr = dynamic_cast<iser::ISerializable*>(m_objectShadowPtr.GetPtr());

	// For the serializable objects memory comparison can be done:
	if (serializablePtr != NULL){
		iser::CMemoryWriteArchive currentState;

		if (serializablePtr->Serialize(currentState)){
			if (currentState == m_lastStoredObjectState){
				return;
			}

			m_lastStoredObjectState = currentState;
		}
	}

	StoreObject(*m_objectShadowPtr.GetPtr());
}


bool CAutoPersistenceComp::LoadObject(const QString& filePath)
{
	bool retVal = false;
	if (m_fileLoaderCompPtr.IsValid() && m_objectCompPtr.IsValid()){
		if (IsVerboseEnabled()){
			SendVerboseMessage(tr("Load data from file %1").arg(filePath));
		}

		// If the watched file itself is loaded, its digest must be known, so that only real changes of the file will be reloaded:
		bool isWatchedFile = *m_reloadOnFileChangeAttrPtr && !filePath.isEmpty() && (QFileInfo(filePath).absoluteFilePath() == GetWatchedFilePath());

		if (LockFile(filePath, false)){
			if (m_loadSaveMutex.tryLock()){
				QByteArray fileDigest;
				if (isWatchedFile){
					fileDigest = CalculateFileDigest(filePath);
				}

				int operationState = m_fileLoaderCompPtr->LoadFromFile(*m_objectCompPtr, filePath);

				m_loadSaveMutex.unlock();

				if (operationState == ifile::IFilePersistence::OS_OK){
					m_isLoadedFromFile = true;

					if (isWatchedFile){
						SetKnownFileDigest(fileDigest);
					}

					retVal = true;
				}
			}
		}
		else{
			SendWarningMessage(0, tr("Locking %1 unsuccesful (load)").arg(filePath));
		}
		UnlockFile();
	}

	return retVal;
}


bool CAutoPersistenceComp::StoreObject(const istd::IChangeable& object)
{
	bool retVal = false;

	if (m_fileLoaderCompPtr.IsValid()){
		QString filePath;
		if (m_filePathCompPtr.IsValid()){
			filePath = m_filePathCompPtr->GetPath();
		}

		bool isFileWatched = *m_reloadOnFileChangeAttrPtr && !filePath.isEmpty();
		bool isFileReplaced = false;

		if (isFileWatched){
			// The file can be incomplete during the store, so the change notifications are deferred until the store is finished:
			++m_activeStoreCount;
		}

		if (IsVerboseEnabled()){
			SendVerboseMessage(tr("Save data to file %1").arg(filePath));
		}

		if (LockFile(filePath, true)){
			if (m_loadSaveMutex.tryLock()){
				// The temporary file is in the folder of the file, not in the folder of the temporary files: the paths in the file
				// stored relative to it would be relative to another folder else, and the file would have to be copied over volumes.
				QString tempFilePath;
				if (!filePath.isEmpty()){
					const QDir targetDir = QFileInfo(filePath).absoluteDir();
					if (!targetDir.exists() && !targetDir.mkpath(targetDir.absolutePath())){
						SendErrorMessage(0, tr("Folder '%1' of the file could not be created").arg(targetDir.absolutePath()));
					}

					tempFilePath = CreateTemporaryFilePath(filePath);
				}

				int operationState = m_fileLoaderCompPtr->SaveToFile(object, tempFilePath);
				if (operationState == ifile::IFilePersistence::OS_OK){
					retVal = true;

					if (!filePath.isEmpty()){
						// Register the digest before the file is replaced, so the change notification of the own store will be recognized:
						QByteArray previousDigest;
						if (isFileWatched){
							QByteArray storedDigest = CalculateFileDigest(tempFilePath);

							QMutexLocker digestLock(&m_knownFileDigestMutex);
							previousDigest = m_knownFileDigest;
							m_knownFileDigest = storedDigest;
						}

						if (ReplaceFile(tempFilePath, filePath)){
							m_isLoadedFromFile = true;

							isFileReplaced = true;
						}
						else{
							QFile::remove(tempFilePath);

							SendErrorMessage(0, tr("File '%1' could not be replaced").arg(filePath));

							if (isFileWatched){
								QMutexLocker digestLock(&m_knownFileDigestMutex);
								m_knownFileDigest = previousDigest;
							}

							retVal = false;
						}
					}
				}
				else if (!tempFilePath.isEmpty()){
					// A part of the file can be written
					QFile::remove(tempFilePath);
				}

				m_loadSaveMutex.unlock();
			}
		}
		else{
			SendWarningMessage(0, tr("Locking %1 unsuccesful (store)").arg(filePath));
		}

		UnlockFile();

		if (isFileWatched){
			QString deferredFilePath;
			{
				QMutexLocker digestLock(&m_knownFileDigestMutex);

				// The store is finished, change notifications are not deferred anymore:
				if (--m_activeStoreCount == 0){
					deferredFilePath = m_deferredFileCheckPath;
					m_deferredFileCheckPath.clear();
				}
			}

			// The store can be done in a worker thread, so the checks are delegated to the component's thread.
			// The check is done only if the file was really replaced: if the store failed, the file on the disk is still the old one
			// and reloading it would discard the object changes, that could not be stored.
			QString storedFilePath = QFileInfo(filePath).absoluteFilePath();
			if (isFileReplaced){
				// The file was replaced, so the watcher has to be re-armed and changes made meanwhile by others have to be checked:
				QMetaObject::invokeMethod(this, "OnFileContentsChanged", Qt::AutoConnection, Q_ARG(QString, storedFilePath));
			}

			if (!deferredFilePath.isEmpty() && (!isFileReplaced || (deferredFilePath != storedFilePath))){
				// Change notification received during the store must be processed now:
				QMetaObject::invokeMethod(this, "OnFileContentsChanged", Qt::AutoConnection, Q_ARG(QString, deferredFilePath));
			}
		}
	}

	return retVal;
}


// reimplemented (icomp::CComponentBase)

void CAutoPersistenceComp::OnComponentCreated()
{
	BaseClass::OnComponentCreated();

	QString filePath;
	if (m_filePathCompPtr.IsValid()){
		filePath = m_filePathCompPtr->GetPath();
	}

	if (*m_restoreOnBeginAttrPtr){
		if (m_fileLoaderCompPtr.IsValid() && m_objectCompPtr.IsValid()){
			LoadObject(filePath);
		}
	}

	if (m_objectModelCompPtr.IsValid()){
		BaseClass2::RegisterModel(m_objectModelCompPtr.GetPtr(), MI_OBJECT);
	}

	if (m_filePathModelCompPtr.IsValid()){
		BaseClass2::RegisterModel(m_filePathModelCompPtr.GetPtr(), MI_FILEPATH);
	}

	if (m_storeOnBeginAttrPtr.IsValid() && *m_storeOnBeginAttrPtr && !QFile::exists(filePath)){
		m_objectCompPtr.EnsureInitialized();
		
		if (m_objectCompPtr.IsValid()){
			StoreObject(*m_objectCompPtr);
		}
	}

	if (*m_reloadOnFileChangeAttrPtr){
		connect(&m_fileWatcher, SIGNAL(fileChanged(const QString&)), this, SLOT(OnFileContentsChanged(const QString&)));
		connect(&m_fileWatcher, SIGNAL(directoryChanged(const QString&)), this, SLOT(OnDirectoryContentsChanged(const QString&)));

		m_isFileWatchingActive = true;

		RearmFileWatcher(GetWatchedFilePath());
	}

	if (m_runtimeStatusCompPtr.IsValid() &&	m_runtimeStatusModelCompPtr.IsValid()){
		BaseClass2::RegisterModel(m_runtimeStatusModelCompPtr.GetPtr(), MI_RUNTIME_STATUS);
	}

	connect(&m_storingTimer, SIGNAL(timeout()), this, SLOT(OnTimeout()));

	TryStartIntervalStore();
}


void CAutoPersistenceComp::OnComponentDestroyed()
{
	BaseClass2::UnregisterAllModels();

	if (!m_runtimeStatusCompPtr.IsValid() || !m_runtimeStatusModelCompPtr.IsValid()){
		disconnect(&m_storingTimer, SIGNAL(timeout()), this, SLOT(OnTimeout()));
		disconnect(&m_fileWatcher, SIGNAL(fileChanged(const QString&)), this, SLOT(OnFileContentsChanged(const QString&)));
		disconnect(&m_fileWatcher, SIGNAL(directoryChanged(const QString&)), this, SLOT(OnDirectoryContentsChanged(const QString&)));

		m_isFileWatchingActive = false;

		m_storingFuture.waitForFinished();

		bool storeOnEnd = *m_storeOnEndAttrPtr || (!m_isLoadedFromFile && *m_storeOnChangeAttrPtr);
		if (storeOnEnd && m_objectCompPtr.IsValid()){
			StoreObject(*m_objectCompPtr.GetPtr());
		}
	}

	BaseClass::OnComponentDestroyed();
}


// reimplemented (imod::CMultiModelDispatcherBase)

void CAutoPersistenceComp::OnModelChanged(int modelId, const istd::IChangeable::ChangeSet& changeSet)
{
	switch (modelId)
	{
		case MI_OBJECT:
		{
			if (changeSet.Contains(istd::IChangeable::CF_NO_UNDO)){
				return;
			}

			m_isObjectChanged = true;

			if (!TryStartIntervalStore()){
				if (*m_storeOnChangeAttrPtr && m_objectCompPtr.IsValid()){
					StoreObject(*m_objectCompPtr.GetPtr());
				}
			}
		}
		break;

		case MI_FILEPATH:
		{
			if (*m_reloadOnFileChangeAttrPtr){
				if (!m_fileWatcher.files().isEmpty()){
					m_fileWatcher.removePaths(m_fileWatcher.files());
				}

				if (!m_fileWatcher.directories().isEmpty()){
					m_fileWatcher.removePaths(m_fileWatcher.directories());
				}

				QMutexLocker digestLock(&m_knownFileDigestMutex);
				m_knownFileDigest.clear();
			}

			if (*m_restoreOnBeginAttrPtr && !m_isLoadedFromFile){
				QString filePath;
				if (m_filePathCompPtr.IsValid()){
					filePath = m_filePathCompPtr->GetPath();
				}

				QFileInfo fileInfo(filePath);
				if (fileInfo.exists()){
					filePath = fileInfo.absoluteFilePath();

					LoadObject(filePath);
				}
			}

			if (*m_reloadOnFileChangeAttrPtr){
				RearmFileWatcher(GetWatchedFilePath());
			}
		}
		break;

		case MI_RUNTIME_STATUS:
			if (m_runtimeStatusCompPtr->GetRuntimeStatus() == ibase::IRuntimeStatusProvider::RS_SHUTDOWN){
				disconnect(&m_storingTimer, SIGNAL(timeout()), this, SLOT(OnTimeout()));
				disconnect(&m_fileWatcher, SIGNAL(fileChanged(const QString&)), this, SLOT(OnFileContentsChanged(const QString&)));
				disconnect(&m_fileWatcher, SIGNAL(directoryChanged(const QString&)), this, SLOT(OnDirectoryContentsChanged(const QString&)));

				m_isFileWatchingActive = false;

				m_storingFuture.waitForFinished();

				bool storeOnEnd = *m_storeOnEndAttrPtr || (!m_isLoadedFromFile && *m_storeOnChangeAttrPtr);
				if (storeOnEnd && m_objectCompPtr.IsValid()){
					StoreObject(*m_objectCompPtr.GetPtr());
				}
			}
			break;

		default:
			break;
	}
}


// private slots

void CAutoPersistenceComp::OnTimeout()
{
	if (!m_isObjectChanged){
		return;
	}

	if (m_storingFuture.isRunning()){
		return;
	}

	if (!m_objectCompPtr.IsValid()){
		return;
	}

	m_objectShadowPtr = m_objectCompPtr->CloneMe(istd::IChangeable::CM_WITH_REFS);
	if (!m_objectShadowPtr.IsValid()){
		return;
	}

#if QT_VERSION >= 0x060000
	m_storingFuture = QtConcurrent::run(&CAutoPersistenceComp::SaveObjectSnapshot, this);
#else
	m_storingFuture = QtConcurrent::run(this, &CAutoPersistenceComp::SaveObjectSnapshot);
#endif
	m_isObjectChanged = false;
}


void CAutoPersistenceComp::OnFileContentsChanged(const QString& path)
{
	if (!m_isFileWatchingActive){
		return;
	}

	// The reload changes the object, which can trigger a (failing) store and its check of the file. The running check covers it already:
	if (m_isFileCheckActive){
		return;
	}

	m_isFileCheckActive = true;

	CheckFileContents(path);

	m_isFileCheckActive = false;
}


void CAutoPersistenceComp::OnDirectoryContentsChanged(const QString& /*path*/)
{
	// Watcher drops the file, if it was removed or replaced (e.g. atomic save). Pick it up again, if it appeared again:
	QString filePath = GetWatchedFilePath();
	if (filePath.isEmpty() || m_fileWatcher.files().contains(filePath)){
		return;
	}

	if (QFile::exists(filePath)){
		OnFileContentsChanged(filePath);
	}
}


// private methods

bool CAutoPersistenceComp::TryStartIntervalStore()
{
	if (		m_storeIntervalAttrPtr.IsValid() &&
				!QCoreApplication::startingUp() &&
				!m_storingTimer.isActive()){
		m_storingTimer.start(qMax(1, int(*m_storeIntervalAttrPtr * 1000)));
	}

	return m_storingTimer.isActive();
}


void CAutoPersistenceComp::CheckFileContents(const QString& path)
{
	if (!m_objectCompPtr.IsValid() || !m_fileLoaderCompPtr.IsValid()){
		return;
	}

	if (path.isEmpty()){
		//Path empty -> no need for copy
		LoadObject(path);

		return;
	}

	// The notification can be outdated, e.g. the check after a store in a worker thread, while the file path was changed meanwhile:
	if (path != GetWatchedFilePath()){
		return;
	}

	// The file is being written by own store in a worker thread, so it can be incomplete. It will be checked after the store is finished:
	// The counter is checked under the mutex, so the deferred path cannot be missed by the finishing store:
	{
		QMutexLocker digestLock(&m_knownFileDigestMutex);
		if (m_activeStoreCount > 0){
			m_deferredFileCheckPath = path;

			return;
		}
	}

	// Re-arm the watcher before reading the file, so that each later change will be notified again:
	RearmFileWatcher(path);

	if (!QFile::exists(path)){
		// File is being replaced, it will be checked again on the directory change
		return;
	}

	// File contents are equal to the last stored or loaded ones (e.g. own call of StoreObject):
	QByteArray currentDigest = CalculateFileDigest(path);
	if (!currentDigest.isEmpty()){
		QMutexLocker digestLock(&m_knownFileDigestMutex);
		if (currentDigest == m_knownFileDigest){
			return;
		}
	}

	if (IsVerboseEnabled()){
		SendVerboseMessage(tr("Detected change of file %1").arg(path));
	}

	// The file itself is loaded, not a copy in the folder of the temporary files: the paths in the file stored relative to it
	// would be taken relative to that folder else. The file is replaced at once by a store (see StoreObject), so it is never
	// read incomplete; its digest is registered by the load.
	LoadObject(path);
}


bool CAutoPersistenceComp::LockFile(const QString& filePath, bool store) const
{
	QMutexLocker lock(&m_fileLockMutex);

#if QT_VERSION >= 0x050000
	QFileInfo fileInfo(filePath);
	bool lockRequired = !filePath.isEmpty();
	lockRequired = lockRequired && fileInfo.exists();
	if (!store){
		//load operation -> Lock is not required when writing is not possible
		lockRequired = lockRequired && *m_enableLockForLoadAttrPtr;
		lockRequired = lockRequired && fileInfo.isWritable();
	}
	if (lockRequired){
		QString lockFilePath = filePath + ".lock";

		if (!m_lockFilePtr.IsValid()){
			m_lockFilePtr.SetPtr(new QLockFile(lockFilePath));
			int staleLockTime = int(*m_staleLockTimeAttrPtr * 1000.0);
			m_lockFilePtr->setStaleLockTime(staleLockTime);
		}

		if (m_lockFilePtr->isLocked()){
			SendWarningMessage(0, tr("Possible deadlock conditions: %1").arg(filePath));
		}

		Q_ASSERT(m_lockFilePtr.IsValid());
		int timeout = int(*m_tryLockTimeoutAttrPtr * 1000.0);
		return m_lockFilePtr->tryLock(timeout);
	}
#else
	Q_UNUSED(filePath);
	Q_UNUSED(store);
#endif

	return true;
}


void CAutoPersistenceComp::UnlockFile() const
{
	QMutexLocker lock(&m_fileLockMutex);

#if QT_VERSION >= 0x050000
	if (m_lockFilePtr.IsValid()){
		m_lockFilePtr->unlock();

		m_lockFilePtr.Reset();
	}
#endif
}


void CAutoPersistenceComp::RearmFileWatcher(const QString& filePath)
{
	if (filePath.isEmpty()){
		return;
	}

	QFileInfo fileInfo(filePath);

	QString directoryPath = fileInfo.absolutePath();
	if (!m_fileWatcher.directories().contains(directoryPath) && QFileInfo(directoryPath).isDir()){
		m_fileWatcher.addPath(directoryPath);
	}

	if (m_fileWatcher.files().contains(filePath)){
		m_fileWatcher.removePath(filePath);
	}

	if (fileInfo.exists()){
		m_fileWatcher.addPath(filePath);
	}
}


QString CAutoPersistenceComp::GetWatchedFilePath() const
{
	if (m_filePathCompPtr.IsValid()){
		QString filePath = m_filePathCompPtr->GetPath();
		if (!filePath.isEmpty()){
			return QFileInfo(filePath).absoluteFilePath();
		}
	}

	return QString();
}


void CAutoPersistenceComp::SetKnownFileDigest(const QByteArray& digest)
{
	QMutexLocker digestLock(&m_knownFileDigestMutex);

	m_knownFileDigest = digest;
}


QByteArray CAutoPersistenceComp::CalculateFileDigest(const QString& filePath)
{
	QFile file(filePath);
	if (!file.open(QIODevice::ReadOnly)){
		return QByteArray();
	}

	QCryptographicHash hash(QCryptographicHash::Sha1);

#if QT_VERSION >= 0x050000
	// Read the file in chunks, not the whole contents at once:
	if (!hash.addData(&file)){
		return QByteArray();
	}
#else
	hash.addData(file.readAll());
#endif

	return hash.result();
}


} // namespace ifile


