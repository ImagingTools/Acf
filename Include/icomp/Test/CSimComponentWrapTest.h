// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QObject>
#include <QtTest/QtTest>


/**
	The life cycle of the simulated components (\c icomp::TSimComponentWrap, \c icomp::TSimSharedComponentPtr).
*/
class CSimComponentWrapTest: public QObject
{
	Q_OBJECT

private Q_SLOTS:
	void init();

	void testDestroy_ComponentWithAttributesIsDestroyedAsCompleteObject();
	void testDestroy_ModelComponentWithAttributesAndReferences();
	void testDestroy_ObserversOfTheModelAreDetached();
	void testDestroy_NotInitializedComponentIsNotDestroyedAsComponent();
	void testDestroy_ContextIsReleased();
};


