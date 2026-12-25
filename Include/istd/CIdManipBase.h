// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#pragma once


// Qt includes
#include <QtCore/QByteArray>

// ACF includes
#include <istd/istd.h>


namespace istd
{


/**
	Base implementation for operations on composed ID objects.
*/
class CIdManipBase
{
public:
	/**
		Split component ID into separated ID's.
	*/
	static bool SplitId(const QByteArray& complexId, QByteArray& baseId, QByteArray& subId);
	/**
		Join base component ID and sub ID into composed component ID.
		If one of them is empty, the result is the other one without a separator.
	*/
	static QByteArray JoinId(const QByteArray& baseId, const QByteArray& subId);
};


}//namespace istd




