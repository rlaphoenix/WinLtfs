set(MODULE_RC "${CMAKE_SOURCE_DIR}/resources/module.rc")
set(MANIFEST "${CMAKE_SOURCE_DIR}/resources/app.manifest")

# Message table for the Event Log source, compiled into winltfs.dll
get_filename_component(sdk_bin "${CMAKE_RC_COMPILER}" DIRECTORY)
find_program(MC_COMPILER mc HINTS "${sdk_bin}" REQUIRED)
set(EVENTLOG_DIR "${CMAKE_CURRENT_BINARY_DIR}/eventlog")
add_custom_command(
	OUTPUT "${EVENTLOG_DIR}/eventlog.rc" "${EVENTLOG_DIR}/MSG00409.bin"
	COMMAND "${MC_COMPILER}" -U -h "${EVENTLOG_DIR}" -r "${EVENTLOG_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/messages/eventlog.mc"
	DEPENDS messages/eventlog.mc
	VERBATIM)

add_library(winltfs SHARED
	engine/args.c
	engine/base64.c
	engine/config_file.c
	engine/dcache.c
	engine/errormap.c
	engine/filename_handling.c
	engine/fs.c
	engine/index_criteria.c
	engine/iosched.c
	engine/kmi.c
	engine/label.c
	engine/ltfs.c
	engine/ltfs_fsops.c
	engine/ltfs_fsops_raw.c
	engine/ltfs_internal.c
	engine/ltfslogging.c
	engine/ltfstrace.c
	engine/options.c
	engine/pathname.c
	engine/periodic_sync.c
	engine/plugin.c
	engine/tape.c
	engine/time_internal.c
	engine/win_util.c
	engine/xattr.c
	engine/xml_common.c
	engine/xml_reader.c
	engine/xml_reader_libltfs.c
	engine/xml_writer.c
	engine/xml_writer_libltfs.c
	engine/iosched/cache_manager.c
	engine/iosched/fcfs.c
	engine/iosched/unified.c
	engine/kmi/flatfile.c
	engine/kmi/key_format_ltfs.c
	engine/kmi/simple.c
	engine/tape/crc32c_crc.c
	engine/tape/filedebug_tc.c
	engine/tape/ltotape.c
	engine/tape/ltotape_diag.c
	engine/tape/ltotape_platform.c
	engine/tape/reed_solomon_crc.c
	"${MODULE_RC}"
	"${EVENTLOG_DIR}/eventlog.rc")
target_compile_definitions(winltfs PRIVATE MODULE_ENGINE)
target_include_directories(winltfs PRIVATE "${EVENTLOG_DIR}")
set_target_properties(winltfs PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_link_libraries(winltfs PRIVATE xmllite rpcrt4 ntdll)

add_executable(ltfs ltfs/main.c ltfs/fs.c ltfs/volume.c ltfs/control.c "${MODULE_RC}" "${MANIFEST}")
target_compile_definitions(ltfs PRIVATE MODULE_LTFS)
target_link_libraries(ltfs PRIVATE winltfs winfsp advapi32 shell32 user32)

foreach(tool mkltfs ltfsck unltfs)
	add_executable(${tool} tools/${tool}.c "${MODULE_RC}" "${MANIFEST}")
	string(TOUPPER ${tool} upper)
	target_compile_definitions(${tool} PRIVATE MODULE_${upper})
	target_link_libraries(${tool} PRIVATE winltfs)
endforeach()

install(TARGETS winltfs ltfs mkltfs ltfsck unltfs RUNTIME DESTINATION .)
