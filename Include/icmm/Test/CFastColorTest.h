// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>


class CFastColorTest: public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void ConstructorTest();
	void InitializerListTest();
	void EnsureElementsCountTest();
	void LabConversionTest();
	void IsSimilarTest();
	void NormalizeTest();
	void ScalarOperatorsTest();
	void ComparisonOperatorsTest();
	void HashTest();
};
