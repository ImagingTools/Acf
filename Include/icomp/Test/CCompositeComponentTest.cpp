// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <icomp/Test/CCompositeComponentTest.h>


// STL includes
#include <functional>
#include <thread>

// Qt includes
#include <QtCore/QElapsedTimer>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSemaphore>

// ACF includes
#include <itest/CStandardTestExecutor.h>
#include <icomp/CCompositeLock.h>
#include <icomp/Test/CTestComposition.h>


namespace
{


constexpr int s_timeoutMs = 10000;


QMutex s_criticalMessagesMutex;
QStringList s_criticalMessages;


void CollectingMessageHandler(QtMsgType type, const QMessageLogContext& /*context*/, const QString& message)
{
	if (type == QtCriticalMsg){
		QMutexLocker locker(&s_criticalMessagesMutex);

		s_criticalMessages.append(message);
	}
}


/**
	Runs both functions at the same time and returns the critical messages written meanwhile.
	The handlers of the components are removed at the end.
	The process is stopped if they do not finish: threads that wait for each other forever cannot be joined.
*/
QStringList RunThreads(const std::function<void()>& firstFunction, const std::function<void()>& secondFunction)
{
	s_criticalMessages.clear();
	QtMessageHandler previousHandler = qInstallMessageHandler(CollectingMessageHandler);

	QSemaphore finished;
	std::thread first([&](){
		firstFunction();
		finished.release();
	});
	std::thread second([&](){
		secondFunction();
		finished.release();
	});

	const bool isFinished = finished.tryAcquire(2, s_timeoutMs);

	qInstallMessageHandler(previousHandler);

	if (!isFinished){
		qFatal("The threads wait for each other in the locks of the composites");
	}

	first.join();
	second.join();

	// They use the local variables of the test, which are destroyed before the components
	CTestNodeComp::SetHandlers(CTestNodeComp::Handler(), CTestNodeComp::Handler());

	return s_criticalMessages;
}


} // namespace


namespace icomp
{


class CCompositeComponentTestAccess
{
public:
	/**
		Waits until a thread waits for the lock of the composite.
	*/
	static bool WaitForWaiter(const CCompositeComponent& composite)
	{
		QElapsedTimer timer;
		timer.start();
		while (composite.m_lock.m_waitingCount.load() == 0){
			if (timer.elapsed() >= s_timeoutMs){
				return false;
			}

			std::this_thread::yield();
		}

		return true;
	}
};


} // namespace icomp


void CCompositeComponentTest::testHandover_ReferencesOfBothCompositesAreResolved()
{
	// The first thread creates E of X, which needs D of Y. The second one creates F of Y, which needs C of X.
	// Each thread owns the lock of its composite when it starts to need the other one.
	CTestComposition composition;
	composition.AddNode("X/C");
	composition.AddNode("X/E");
	composition.AddNode("Y/D");
	composition.AddNode("Y/F");
	composition.SetReference("X/E", "Y/D");
	composition.SetReference("Y/F", "X/C");
	composition.CreateComposites();

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	QByteArray referenceOfE;
	QByteArray referenceOfF;

	CTestNodeComp::SetHandlers([&](const QByteArray& path, const CTestNodeComp& node){
		if (path == "X/E"){
			firstOwns.release();
			secondOwns.acquire();

			referenceOfE = node.GetReferencePath();
		}
		else if (path == "Y/F"){
			secondOwns.release();
			firstOwns.acquire();

			referenceOfF = node.GetReferencePath();
		}
	}, CTestNodeComp::Handler());

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	const QStringList messages = RunThreads(
				[&](){ composition.GetNode("X/E"); },
				[&](){ composition.GetNode("Y/F"); });

	QCOMPARE(referenceOfE, QByteArray("Y/D"));
	QCOMPARE(referenceOfF, QByteArray("X/C"));
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n')));
}


void CCompositeComponentTest::testHandover_ComponentBeingCreatedByTheSuspendedThreadIsRejected()
{
	// A circular dependency: E of X needs F of Y, F needs G of X, and G needs E.
	// The first thread creates E, the second one creates F. Only the second thread can be let in, to create G in X.
	// There it needs E, which the first thread cannot finish before: G does not get it during its creation.
	CTestComposition composition;
	composition.AddNode("X/E");
	composition.AddNode("X/G");
	composition.AddNode("Y/F");
	composition.SetReference("X/E", "Y/F");
	composition.SetReference("Y/F", "X/G");
	composition.SetReference("X/G", "X/E");
	composition.CreateComposites();

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	QByteArray referenceOfE;
	QByteArray referenceOfF;
	QByteArray referenceOfG = "not set";

	CTestNodeComp::SetHandlers([&](const QByteArray& path, const CTestNodeComp& node){
		if (path == "X/E"){
			firstOwns.release();
			secondOwns.acquire();

			referenceOfE = node.GetReferencePath();
		}
		else if (path == "Y/F"){
			secondOwns.release();
			firstOwns.acquire();

			referenceOfF = node.GetReferencePath();
		}
		else if (path == "X/G"){
			referenceOfG = node.GetReferencePath();
		}
	}, CTestNodeComp::Handler());

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	const QStringList messages = RunThreads(
				[&](){ composition.GetNode("X/E"); },
				[&](){ composition.GetNode("Y/F"); });

	QCOMPARE(referenceOfE, QByteArray("Y/F"));
	QCOMPARE(referenceOfF, QByteArray("X/G"));
	QCOMPARE(referenceOfG, QByteArray());
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QVERIFY(!messages.filter("subcomponent E is being created by a thread that waits for this thread").isEmpty());

	// The reference is resolved when it is used after E has been finished
	QCOMPARE(composition.GetNode("X/G")->GetReferencePath(), QByteArray("X/E"));
}


void CCompositeComponentTest::testHandover_ThreadThatNeedsNoUnfinishedComponentIsPreferred()
{
	// F of Y needs P of X, P needs S, S needs E, and E needs D of Y: no circular dependency.
	// The first thread creates E, the second one creates F and closes the circle. The second thread would be the first
	// candidate, but S could not get E from it. If the first thread is let in to create D, everything is resolved.
	CTestComposition composition;
	composition.AddNode("X/E");
	composition.AddNode("X/P");
	composition.AddNode("X/S");
	composition.AddNode("Y/D");
	composition.AddNode("Y/F");
	composition.SetReference("X/E", "Y/D");
	composition.SetReference("X/S", "X/E");
	composition.SetReferences("X/P", CTestComposition::Paths() << "X/S");
	composition.SetReference("Y/F", "X/P");
	composition.CreateComposites();

	const icomp::CCompositeComponent& compositeY = composition.GetComposite("Y");

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	bool isFirstWaiting = false;
	QByteArray referenceOfE;
	QByteArray referenceOfF;
	QByteArray referenceOfP;
	QByteArray referenceOfS;

	CTestNodeComp::SetHandlers([&](const QByteArray& path, const CTestNodeComp& node){
		if (path == "X/E"){
			firstOwns.release();
			secondOwns.acquire();

			referenceOfE = node.GetReferencePath();
		}
		else if (path == "Y/F"){
			secondOwns.release();
			firstOwns.acquire();

			isFirstWaiting = icomp::CCompositeComponentTestAccess::WaitForWaiter(compositeY);

			referenceOfF = node.GetReferencePath();
		}
		else if (path == "X/P"){
			referenceOfP = node.GetReferencePathAt(0);
		}
		else if (path == "X/S"){
			referenceOfS = node.GetReferencePath();
		}
	}, CTestNodeComp::Handler());

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	const QStringList messages = RunThreads(
				[&](){ composition.GetNode("X/E"); },
				[&](){ composition.GetNode("Y/F"); });

	QVERIFY(isFirstWaiting);
	QCOMPARE(referenceOfE, QByteArray("Y/D"));
	QCOMPARE(referenceOfF, QByteArray("X/P"));
	QCOMPARE(referenceOfP, QByteArray("X/S"));
	QCOMPARE(referenceOfS, QByteArray("X/E"));
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n')));
}


void CCompositeComponentTest::testHandover_RejectedReferencesAreResolvedLater()
{
	// The second thread creates M of X while the first one is creating E of X. M needs E, and it needs K of Z, which
	// needs the interface that X exports from E. Both are looked for during the creation and must not stay unresolved.
	CTestComposition composition;
	composition.AddNode("X/E");
	composition.AddNode("X/H");
	composition.AddNode("X/M");
	composition.AddNode("Y/F");
	composition.AddNode("Z/K");
	composition.ExportInterface("X/E");
	composition.SetReference("X/E", "Y/F");
	composition.SetReference("Y/F", "X/M");
	composition.SetReference("X/M", "Z/K");
	composition.SetReferences("X/M", CTestComposition::Paths() << "X/E" << "X/H");
	composition.SetReference("Z/K", "X");
	composition.CreateComposites();

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	QByteArray referenceOfK = "not set";
	QByteArray firstReferenceOfM = "not set";
	QByteArray secondReferenceOfM = "not set";

	CTestNodeComp::SetHandlers([&](const QByteArray& path, const CTestNodeComp& node){
		if (path == "X/E"){
			firstOwns.release();
			secondOwns.acquire();

			node.GetReferencePath();
		}
		else if (path == "Y/F"){
			secondOwns.release();
			firstOwns.acquire();

			node.GetReferencePath();
		}
		else if (path == "X/M"){
			node.GetReferencePath();

			firstReferenceOfM = node.GetReferencePathAt(0);
			secondReferenceOfM = node.GetReferencePathAt(1);
		}
		else if (path == "Z/K"){
			referenceOfK = node.GetReferencePath();
		}
	}, CTestNodeComp::Handler());

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	RunThreads(
				[&](){ composition.GetNode("X/E"); },
				[&](){ composition.GetNode("Y/F"); });

	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
	QCOMPARE(referenceOfK, QByteArray());
	QCOMPARE(firstReferenceOfM, QByteArray());
	QCOMPARE(secondReferenceOfM, QByteArray("X/H"));

	QCOMPARE(composition.GetNode("Z/K")->GetReferencePath(), QByteArray("X/E"));
	QCOMPARE(composition.GetNode("X/M")->GetReferencePathAt(0), QByteArray("X/E"));
	QCOMPARE(composition.GetNode("X/M")->GetReferencePathAt(1), QByteArray("X/H"));
}


void CCompositeComponentTest::testExclusive_CompositeBeingDeinitializedIsNotEntered()
{
	// The first thread takes the context of X away, and E of X needs D of Y in OnComponentDestroyed().
	// The second thread creates F of Y, which needs C of X. It closes the circle, so it would be let in first,
	// but nothing may be created in X any more: the first thread has to be let in to Y.
	CTestComposition composition;
	composition.AddNode("X/C");
	composition.AddNode("X/E");
	composition.AddNode("Y/D");
	composition.AddNode("Y/F");
	composition.CreateComposites();

	icomp::CCompositeComponent& compositeX = composition.GetComposite("X");
	icomp::CCompositeComponent& compositeY = composition.GetComposite("Y");

	QSemaphore firstOwns;
	QSemaphore secondOwns;
	bool isFirstWaiting = false;
	bool isDCreated = false;
	bool isCCreated = false;

	CTestNodeComp::SetHandlers(
				[&](const QByteArray& path, const CTestNodeComp& /*node*/){
		if (path == "Y/F"){
			secondOwns.release();
			firstOwns.acquire();

			isFirstWaiting = icomp::CCompositeComponentTestAccess::WaitForWaiter(compositeY);

			compositeX.GetSubcomponent("C");
		}
		else if (path == "X/C"){
			isCCreated = true;
		}
	},
				[&](const QByteArray& path, const CTestNodeComp& /*node*/){
		if (path == "X/E"){
			firstOwns.release();
			secondOwns.acquire();

			isDCreated = (compositeY.GetSubcomponent("D") != nullptr);
		}
	});

	QVERIFY(composition.GetNode("X/E") != nullptr);

	const int handoverCount = icomp::CCompositeLock::GetHandoverCount();

	RunThreads(
				[&](){ compositeX.SetComponentContext(icomp::IComponentContextSharedPtr(), nullptr, false); },
				[&](){ compositeY.GetSubcomponent("F"); });

	QVERIFY(isFirstWaiting);
	QVERIFY(isDCreated);
	QVERIFY(!isCCreated);
	QCOMPARE(icomp::CCompositeLock::GetHandoverCount(), handoverCount + 1);
}


void CCompositeComponentTest::testExport_ComponentOfAnExportedCompositeIsFound()
{
	CTestComposition composition;
	composition.AddNode("X/C");
	composition.ExportComposite("X", "Exported");
	composition.CreateComposites();

	const ITestNode* nodePtr = composition.GetExportedNode("Exported/C");
	QVERIFY(nodePtr != nullptr);
	QCOMPARE(nodePtr->GetNode().GetPath(), QByteArray("X/C"));

	// The components of a composite are not exported under their own names
	QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Subcomponent C not found"));
	QVERIFY(composition.GetExportedNode("C") == nullptr);
}


I_ADD_TEST(CCompositeComponentTest);


