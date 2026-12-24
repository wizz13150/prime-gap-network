# Native PGN consensus/work dependencies belong to every Core frontend.
# Qt panel tests consume these targets; they do not enable production sources.
include_guard(GLOBAL)

# Use the same BLS12-381 implementation for block admission and cold replay.
include(FetchContent)
FetchContent_Declare(pgn_blst
  GIT_REPOSITORY https://github.com/supranational/blst.git
  GIT_TAG e7f90de551e8df682f3cc99067d204d8b90d27ad
)
FetchContent_MakeAvailable(pgn_blst)
enable_language(ASM)
add_library(pgn-blst STATIC
  ${pgn_blst_SOURCE_DIR}/src/server.c
  ${pgn_blst_SOURCE_DIR}/build/assembly.S
)
set_target_properties(pgn-blst PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_options(pgn-blst PRIVATE $<$<COMPILE_LANGUAGE:C>:-fno-builtin>)
target_include_directories(pgn-blst PUBLIC ${pgn_blst_SOURCE_DIR}/bindings)
target_link_libraries(riecoin_node PUBLIC pgn-blst)

# Build the same count provider used by the Windows and Ubuntu Light Miner.
add_executable(pgn-count-proof EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_LIST_DIR}/light/native_compact_gold_count_producer.cpp)
target_link_libraries(pgn-count-proof PRIVATE pgn-blst)

# A relay-only Core does not need a desktop secret store.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(PGN_LIGHT_SECRET QUIET IMPORTED_TARGET libsecret-1)
  endif()
endif()
if(WIN32 OR TARGET PkgConfig::PGN_LIGHT_SECRET)
  add_executable(pgn-light-key-provider EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/light/native_work_signer.cpp)
  target_link_libraries(pgn-light-key-provider PRIVATE riecoin_common riecoin_util univalue)
  if(WIN32)
    target_link_libraries(pgn-light-key-provider PRIVATE crypt32)
  else()
    target_compile_definitions(pgn-light-key-provider PRIVATE PGN_LINUX_WORK_VAULT=1)
    target_link_libraries(pgn-light-key-provider PRIVATE PkgConfig::PGN_LIGHT_SECRET)
  endif()
endif()

# PGN public common headers expose Boost.MultiIndex types. Declare their
# dependency explicitly so a private SDK works without global compiler headers.
target_link_libraries(riecoin_common PUBLIC Boost::headers)
target_link_libraries(riecoin_node PUBLIC Boost::headers)
target_sources(riecoin_common PRIVATE
  ${PROJECT_SOURCE_DIR}/src/pgn/vanity_public_search.cpp
  ${PROJECT_SOURCE_DIR}/src/pgn/vanity_key_completion.cpp
  ${PROJECT_SOURCE_DIR}/src/pgn/vanity_prefix_plan.cpp
  ${PROJECT_SOURCE_DIR}/src/pgn/vanity_orbit_completion.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/utxo_owner_authorization.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/scientific_fact.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/ticket_request.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/gap_verification.cpp)

target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/audit_operator_policy.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/ticket_request_confirmation.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/ticket_seed.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/candidate_range_plan.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/chain_range_policy.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/candidate_range_schedule.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/candidate_range_reader.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/candidate_reserved_science.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/candidate_block_science.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/chain_science_policy.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/native_hourly_activation.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/request_registry.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/proposed_ticket_requests.cpp)
target_sources(riecoin_node PRIVATE ${PROJECT_SOURCE_DIR}/src/pgn/request_history_archive.cpp)
target_link_libraries(riecoin_node PRIVATE pgn-committed-gap)
