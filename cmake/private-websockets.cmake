# Import by a plugin-specific DLL name. Otherwise the Windows loader may
# silently reuse another plugin's Qt6WebSockets.dll from the process.
get_target_property(configs Qt6::WebSockets IMPORTED_CONFIGURATIONS)
foreach(config IN LISTS configs)
  if(config MATCHES "^(RELEASE|RELWITHDEBINFO)$")
    get_target_property(qt_ws Qt6::WebSockets IMPORTED_LOCATION_${config})
    break()
  endif()
endforeach()
execute_process(COMMAND "${CMAKE_LINKER}" /dump /exports "${qt_ws}"
  OUTPUT_VARIABLE exports COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "[?][^ \t\r\n]+QWebSocket@@[^ \t\r\n]+" symbols "${exports}")
if(NOT symbols)
  message(FATAL_ERROR "Missing QWebSocket exports in ${qt_ws}")
endif()
set(def "${CMAKE_CURRENT_BINARY_DIR}/ControlWireSockets.def")
set(lib "${CMAKE_CURRENT_BINARY_DIR}/ControlWireSockets.lib")
file(WRITE "${def}" "LIBRARY ControlWireSockets.dll\nEXPORTS\n")
foreach(symbol IN LISTS symbols)
  if(symbol MATCHES "staticMetaObject")
    string(APPEND symbol " DATA")
  endif()
  file(APPEND "${def}" "${symbol}\n")
endforeach()
execute_process(COMMAND "${CMAKE_AR}" /nologo /machine:x64 "/def:${def}" "/out:${lib}"
  COMMAND_ERROR_IS_FATAL ANY)
# Use the SDK headers but link only the private import library, regardless
# of Qt's mapping between Release and RelWithDebInfo configurations.
target_include_directories(controlwire-core PRIVATE "$<TARGET_PROPERTY:Qt6::WebSockets,INTERFACE_INCLUDE_DIRECTORIES>")
target_compile_definitions(controlwire-core PRIVATE QT_WEBSOCKETS_LIB)
target_link_libraries(controlwire-core PRIVATE Qt6::Network "${lib}")
