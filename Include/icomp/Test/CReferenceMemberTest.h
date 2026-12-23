// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>


/**
	The lazy resolution of the references (\c icomp::TReferenceMember, \c icomp::TMultiReferenceMember).
*/
class CReferenceMemberTest: public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void testReference_IsResolved();
	void testReference_IsNotLockedWhileTheComponentIsGot();
	void testReference_ExportedInterfaceIsResolvedWithoutMemberMutex();
	void testReference_ReinitializationDuringResolutionIsNotBlocked();
	void testMultiReference_IsNotLockedWhileTheComponentsAreGot();
};


