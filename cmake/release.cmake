# What this build announces as its release (`bridge_release`, NOVA-SDK PROTOCOL.md 4.3): NOVA_HEN_RELEASE when
# .github/workflows/release.yml built it, "<project version>-local" for any other build.
# Included by CMakeLists.txt; tests/test_release.py also runs it alone, with cmake -P.
#
# GITHUB_WORKFLOW_REF names the workflow that was started, also inside ci.yml when release.yml calls it. This guards
# against mistakes, not against someone who sets that variable or edits the source.
set(NOVA_HEN_ANNOUNCED "${PROJECT_VERSION}-local")
if(NOT "${NOVA_HEN_RELEASE}" STREQUAL "")
  string(REPLACE "." "\\." _version "${PROJECT_VERSION}")
  # Apps read at most 9 digits of N (PROTOCOL.md 4.3).
  if(NOT NOVA_HEN_RELEASE MATCHES "^${_version}(-dev\\.[1-9][0-9]*)?$" OR
     NOVA_HEN_RELEASE MATCHES "[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]$")
    message(FATAL_ERROR "NOVA_HEN_RELEASE is \"${NOVA_HEN_RELEASE}\": it must be ${PROJECT_VERSION} or ${PROJECT_VERSION}-dev.<N>")
  endif()
  if(NOT "$ENV{GITHUB_WORKFLOW_REF}" MATCHES "^NosferatuZodd7/NOVA-HEN/\\.github/workflows/release\\.yml@")
    message(FATAL_ERROR "NOVA_HEN_RELEASE is only for .github/workflows/release.yml; leave it empty in any other build")
  endif()
  set(NOVA_HEN_ANNOUNCED "${NOVA_HEN_RELEASE}")
endif()
message(STATUS "bridge_release: ${NOVA_HEN_ANNOUNCED} (workflow: $ENV{GITHUB_WORKFLOW_REF})")
