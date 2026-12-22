lpg_engine_dependency_options(ENTT ON)
if(LPG_ENGINE_DEP_ENTT_ENABLE)
  lpg_engine_add_dependency_project(ENTT "${CMAKE_CURRENT_LIST_DIR}/entt" entt)

  if(NOT TARGET EnTT::EnTT)
    message(FATAL_ERROR "The EnTT subproject did not define its EnTT::EnTT target")
  endif()
endif()
