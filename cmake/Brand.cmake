# Product identity. Defaults come from brand.env at the repo root (shared with the shell and installer scripts);
# any value can still be overridden on the command line (-DBRAND_NAME=...).

file(STRINGS "${CMAKE_SOURCE_DIR}/brand.env" _brand_lines REGEX "^BRAND_[A-Z_]+=")
foreach (_line IN LISTS _brand_lines)
    string(REGEX MATCH "^(BRAND_[A-Z_]+)=(.*)$" _ "${_line}")
    string(STRIP "${CMAKE_MATCH_2}" _brand_value)
    set(${CMAKE_MATCH_1} "${_brand_value}" CACHE STRING "From brand.env")
endforeach ()

foreach (_required BRAND_NAME BRAND_EXE BRAND_CORE_EXE BRAND_ID BRAND_COMPANY BRAND_PROXY_SHOP_URL)
    if ("${${_required}}" STREQUAL "")
        message(FATAL_ERROR "${_required} is empty: set it in brand.env")
    endif ()
endforeach ()

if (BRAND_ID MATCHES "[^a-z0-9]")
    message(FATAL_ERROR "BRAND_ID must be lower-case letters and digits only")
endif ()
string(LENGTH "${BRAND_ID}-tun" _brand_tun_len)
if (_brand_tun_len GREATER 15)
    message(FATAL_ERROR "BRAND_ID is too long: '${BRAND_ID}-tun' exceeds the 15-character interface name limit")
endif ()

message(STATUS "Brand: ${BRAND_NAME} (${BRAND_EXE} / ${BRAND_CORE_EXE}, id ${BRAND_ID})")
configure_file("${CMAKE_SOURCE_DIR}/cmake/Brand.h.in" "${CMAKE_BINARY_DIR}/Brand.h" @ONLY)
