# Copyright (C) 2026 Qore Technologies, s.r.o.
# Verify that every Doxygen input path listed in DOX_INPUTS exists and is a regular file.

if (NOT DEFINED DOX_INPUTS)
    message(FATAL_ERROR "DOX_INPUTS is empty; refusing to build documentation without inputs")
endif()

set(_inputs "${DOX_INPUTS}")
list(REMOVE_ITEM _inputs "")
list(LENGTH _inputs _input_count)
if (_input_count EQUAL 0)
    message(FATAL_ERROR "DOX_INPUTS is empty; refusing to build documentation without inputs")
endif()

set(_missing "")
foreach(_input IN LISTS _inputs)
    if (NOT EXISTS "${_input}" OR IS_DIRECTORY "${_input}")
        list(APPEND _missing "${_input}")
    endif()
endforeach()

list(LENGTH _missing _missing_count)
if (_missing_count GREATER 0)
    string(JOIN "\n  " _missing_str ${_missing})
    message(FATAL_ERROR "Missing Doxygen input file(s):\n  ${_missing_str}")
endif()
