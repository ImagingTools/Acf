// SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later OR GPL-3.0-or-later OR LicenseRef-ACF-Commercial
#include <iser/Test/CMinimalVersionInfoTest.h>


// ACF includes
#include <iser/CMinimalVersionInfo.h>
#include <iser/ISerializable.h>
#include <itest/CStandardTestExecutor.h>


namespace
{


class CVersionedObject: virtual public iser::ISerializable
{
public:
	// reimplemented (iser::ISerializable)
	virtual bool Serialize(iser::IArchive& /*archive*/) override
	{
		return true;
	}

	virtual quint32 GetMinimalVersion(int versionId) const override
	{
		return versionId == iser::IVersionInfo::AcfVersionId ? 5 : 7;
	}
};


} // namespace


void CMinimalVersionInfoTest::VersionOfObjectTest()
{
	CVersionedObject object;
	iser::CMinimalVersionInfo versionInfo(&object);
	QVERIFY(versionInfo.AddId(iser::IVersionInfo::UserVersionId, "User"));

	quint32 version = 0;
	QVERIFY(versionInfo.GetVersionNumber(iser::IVersionInfo::AcfVersionId, version));
	QCOMPARE(version, quint32(5));
	QVERIFY(versionInfo.GetVersionNumber(iser::IVersionInfo::UserVersionId, version));
	QCOMPARE(version, quint32(7));
}


void CMinimalVersionInfoTest::NoObjectTest()
{
	iser::CMinimalVersionInfo versionInfo(nullptr);
	QVERIFY(!versionInfo.AddId(iser::IVersionInfo::UserVersionId, "User"));
	QVERIFY(versionInfo.GetVersionIds().isEmpty());

	quint32 version = 0;
	QVERIFY(!versionInfo.GetVersionNumber(iser::IVersionInfo::AcfVersionId, version));
	QCOMPARE(version, quint32(iser::IVersionInfo::UnknownVersion));
}


I_ADD_TEST(CMinimalVersionInfoTest);


