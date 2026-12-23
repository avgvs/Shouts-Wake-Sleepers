# Applies patches/commonlibsse-ng-skyrim-1.7.patch to a CommonLibSSE-NG source folder, once.
#
# CharmedBaryon's CommonLibSSE-NG (MIT) predates Skyrim 1.7.99. The patch adds:
# - reading the new address library format (format 5, versionlib-1-7-*.bin);
# - the SKSE flag kVersionIndependentEx_AddressLibraryV5, without which SKSE 2.3+ won't load the plugin;
# - treating 1.7.x as AE instead of SE.
set(COMMONLIB_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/commonlibsse-ng-skyrim-1.7.patch")
cmake_path(NORMAL_PATH COMMONLIB_PATCH)

function(apply_commonlib_patch a_dir)
	find_package(Git REQUIRED)
	# Already applied? Then the patch can be reversed cleanly.
	execute_process(
		COMMAND "${GIT_EXECUTABLE}" apply --reverse --check --ignore-whitespace "${COMMONLIB_PATCH}"
		WORKING_DIRECTORY "${a_dir}"
		RESULT_VARIABLE _applied
		OUTPUT_QUIET ERROR_QUIET)
	if(_applied EQUAL 0)
		message(STATUS "CommonLibSSE-NG Skyrim 1.7 patch: already applied")
		return()
	endif()
	execute_process(
		COMMAND "${GIT_EXECUTABLE}" apply --ignore-whitespace "${COMMONLIB_PATCH}"
		WORKING_DIRECTORY "${a_dir}"
		RESULT_VARIABLE _result
		ERROR_VARIABLE _error)
	if(NOT _result EQUAL 0)
		message(FATAL_ERROR "Could not apply ${COMMONLIB_PATCH} to ${a_dir}:\n${_error}")
	endif()
	message(STATUS "CommonLibSSE-NG Skyrim 1.7 patch: applied")
endfunction()
