// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>


/**
	Composite components whose components need each other while two threads create them:
	what the composite tells its lock (\c icomp::CCompositeLock), and what the references get.
	Also the access to the components of a composite that is exported as a whole.
*/
class CCompositeComponentTest: public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void testHandover_ReferencesOfBothCompositesAreResolved();
	void testHandover_ComponentBeingCreatedByTheSuspendedThreadIsRejected();
	void testExclusive_CompositeBeingDeinitializedIsNotEntered();
	void testDeferred_ContextIsTakenAwayAfterTheSuspendedOwnerHasFinished_data();
	void testDeferred_ContextIsTakenAwayAfterTheSuspendedOwnerHasFinished();
	void testDeferred_LastContextIsUsed();
	void testExport_ComponentOfAnExportedCompositeIsFound();
};


