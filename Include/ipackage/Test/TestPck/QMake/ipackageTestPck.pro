TARGET = ipackageTestPck

include(../../../../../Config/QMake/GeneralConfig.pri)

TEMPLATE = lib

# The package directories of the configurations are searched for *.arp, this package must not be found there
TARGET_EXT = .testarp

# The package is loaded from the directory of the test
DESTDIR = $$OUT_PWD/../../../../../Bin/$$COMPILER_DIR/Tests

!win32-msvc*{
	CONFIG += plugin no_plugin_name_prefix
	QMAKE_CFLAGS += -fPIC
	QMAKE_EXTENSION_SHLIB = testarp

	# due a bug in QMake we need manual renaming of the package files:
	linux{
		QMAKE_POST_LINK += mv $$DESTDIR/$${TARGET}.so $$DESTDIR/$${TARGET}.testarp
	}
}
else{
	CONFIG += dll
}

HEADERS += $$files($$_PRO_FILE_PWD_/../*.h, false)
SOURCES += $$files($$_PRO_FILE_PWD_/../*.cpp, false)

QT -= gui

include(../../../../../Config/QMake/AcfStd.pri)
