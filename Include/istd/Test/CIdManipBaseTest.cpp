// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <istd/Test/CIdManipBaseTest.h>


// ACF includes
#include <istd/CIdManipBase.h>
#include <itest/CStandardTestExecutor.h>


void CIdManipBaseTest::testJoinId_data()
{
	QTest::addColumn<QByteArray>("baseId");
	QTest::addColumn<QByteArray>("subId");
	QTest::addColumn<QByteArray>("completeId");

	QTest::newRow("both") << QByteArray("Base") << QByteArray("Sub") << QByteArray("Base/Sub");
	QTest::newRow("composed sub ID") << QByteArray("Base") << QByteArray("Sub/Rest") << QByteArray("Base/Sub/Rest");
	QTest::newRow("no sub ID") << QByteArray("Base") << QByteArray() << QByteArray("Base");
	QTest::newRow("no base ID") << QByteArray() << QByteArray("Sub") << QByteArray("Sub");
	QTest::newRow("none") << QByteArray() << QByteArray() << QByteArray();
}


void CIdManipBaseTest::testJoinId()
{
	QFETCH(QByteArray, baseId);
	QFETCH(QByteArray, subId);
	QFETCH(QByteArray, completeId);

	QCOMPARE(istd::CIdManipBase::JoinId(baseId, subId), completeId);
}


void CIdManipBaseTest::testSplitId_data()
{
	QTest::addColumn<QByteArray>("completeId");
	QTest::addColumn<bool>("isComposed");
	QTest::addColumn<QByteArray>("baseId");
	QTest::addColumn<QByteArray>("subId");

	QTest::newRow("both") << QByteArray("Base/Sub") << true << QByteArray("Base") << QByteArray("Sub");
	QTest::newRow("composed sub ID") << QByteArray("Base/Sub/Rest") << true << QByteArray("Base") << QByteArray("Sub/Rest");
	QTest::newRow("no sub ID") << QByteArray("Base") << false << QByteArray("Base") << QByteArray();
}


void CIdManipBaseTest::testSplitId()
{
	QFETCH(QByteArray, completeId);
	QFETCH(bool, isComposed);
	QFETCH(QByteArray, baseId);
	QFETCH(QByteArray, subId);

	QByteArray splitBaseId;
	QByteArray splitSubId;
	QCOMPARE(istd::CIdManipBase::SplitId(completeId, splitBaseId, splitSubId), isComposed);
	QCOMPARE(splitBaseId, baseId);
	QCOMPARE(splitSubId, subId);
}


I_ADD_TEST(CIdManipBaseTest);

