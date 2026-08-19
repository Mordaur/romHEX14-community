add_library(checksum_bosch_me7 SHARED
    BoschME7Plugin.cpp
    BoschME7Plugin.h
    ${CMAKE_SOURCE_DIR}/src/checksums/BoschME7.cpp
    ${CMAKE_SOURCE_DIR}/src/checksums/BoschME7.h
    ${CMAKE_SOURCE_DIR}/src/checksums/Me7Descriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/checksums/Me7Descriptor.h
    ${CMAKE_SOURCE_DIR}/src/checksums/Me7BlockChecksum.cpp
    ${CMAKE_SOURCE_DIR}/src/checksums/Me7BlockChecksum.h
    ${CMAKE_SOURCE_DIR}/src/checksums/Me7Correction.cpp
    ${CMAKE_SOURCE_DIR}/src/checksums/Me7Correction.h
)

target_include_directories(checksum_bosch_me7 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/checksums
)

target_link_libraries(checksum_bosch_me7 PRIVATE
    Qt6::Core
)

set_target_properties(checksum_bosch_me7 PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/checksums"
    PREFIX "lib"
)
