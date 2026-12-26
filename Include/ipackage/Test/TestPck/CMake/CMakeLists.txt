project(ipackageTestPck LANGUAGES CXX)

include(${ACFDIR}/Config/CMake/ComponentConfig.cmake)

# The package directories of the configurations are searched for *.arp, this package must not be found there
set_target_properties(${PROJECT_NAME} PROPERTIES SUFFIX ".testarp")

target_link_libraries(${PROJECT_NAME} ${ACF_PACKAGE_LINK_SCOPE}
	icomp
)
