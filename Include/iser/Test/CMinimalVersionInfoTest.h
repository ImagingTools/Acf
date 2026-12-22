// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>


/**
	Test of iser::CMinimalVersionInfo with and without a serializable object.
*/
class CMinimalVersionInfoTest: public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void VersionOfObjectTest();
	void NoObjectTest();
};


