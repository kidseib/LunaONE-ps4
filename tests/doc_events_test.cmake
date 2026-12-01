# SPDX-License-Identifier: GPL-3.0-only
#
# The console docs tell a tester which journal line proves each step. Those
# names are hand-copied from the code, and a stale one costs a console session:
# this test reads every `event=<name>` the docs cite and fails unless the code
# either passes that name to LogRuntimeEvent or writes the whole `event=<name>`
# token into a line itself.
#
# Run: cmake -DROOT=<repository root> -P tests/doc_events_test.cmake

if(NOT DEFINED ROOT)
    message(FATAL_ERROR "Pass -DROOT=<repository root>")
endif()

set(documents
    "${ROOT}/docs/CONSOLE-CHECKLIST.md"
    "${ROOT}/docs/ROADMAP.md"
    "${ROOT}/app/ps4/README.md")

set(cited "")
foreach(document IN LISTS documents)
    if(NOT EXISTS "${document}")
        continue()
    endif()
    file(READ "${document}" text)
    # Markdown rows wrap, so the search runs on the whole document.
    string(REGEX MATCHALL "event=[A-Za-z0-9_]+" matches "${text}")
    foreach(match IN LISTS matches)
        string(SUBSTRING "${match}" 6 -1 name)
        list(APPEND cited "${name}")
    endforeach()
endforeach()

if(cited)
    list(REMOVE_DUPLICATES cited)
    list(SORT cited)
endif()

file(GLOB_RECURSE sources
    "${ROOT}/app/*.c"
    "${ROOT}/app/*.h"
    "${ROOT}/app/*.cpp"
    "${ROOT}/app/*.hpp"
    "${ROOT}/app/*.mm"
    # The self-check is one translation unit in section files included by
    # app/ps4/selfcheck.cpp; they are sources like any other and the names the
    # docs cite are written there.
    "${ROOT}/app/*.inc")

set(all_sources "")
foreach(source IN LISTS sources)
    file(READ "${source}" body)
    string(APPEND all_sources "${body}\n")
endforeach()

set(missing "")
foreach(name IN LISTS cited)
    # LogRuntimeEvent("category", "name", ...) keeps the bare name as a literal;
    # the journal's own lines build the finished token in one string.
    string(FIND "${all_sources}" "\"${name}\"" quoted)
    string(FIND "${all_sources}" "event=${name}" token)
    if(quoted EQUAL -1 AND token EQUAL -1)
        list(APPEND missing "${name}")
    endif()
endforeach()

if(missing)
    string(REPLACE ";" ", " missing_text "${missing}")
    message(FATAL_ERROR
        "The docs cite event names the code never writes: ${missing_text}")
endif()

list(LENGTH cited count)
message(STATUS "${count} documented event names all exist in app/")
