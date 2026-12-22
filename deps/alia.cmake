lpg_engine_dependency_options(ALIA ON)
lpg_engine_dependency_static_option(ALIA OFF)
if(LPG_ENGINE_DEP_ALIA_ENABLE)
  # alia has its own static/shared switch and ignores BUILD_SHARED_LIBS.
  set(ALIA_STATIC "${LPG_ENGINE_DEP_ALIA_STATIC}" CACHE BOOL "Set by LPG_ENGINE_DEP_ALIA_STATIC" FORCE)
  set(ALIA_BUILD_EXAMPLES OFF CACHE BOOL "Disable alia's examples" FORCE)
  set(ALIA_BUILD_TESTS OFF CACHE BOOL "Disable alia's tests" FORCE)
  lpg_engine_add_dependency_project(ALIA "${CMAKE_CURRENT_LIST_DIR}/alia" alia)

  if(NOT TARGET alia)
    message(FATAL_ERROR "The alia subproject did not define its alia target")
  endif()
endif()
