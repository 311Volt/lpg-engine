lpg_engine_dependency_options(BULLET3 ON)
# Static by default: Bullet's sources carry no DLL export annotations.
lpg_engine_dependency_static_option(BULLET3 ON)
if(LPG_ENGINE_DEP_BULLET3_ENABLE)
  set(BUILD_BULLET2_DEMOS OFF CACHE BOOL "Disable Bullet's demos" FORCE)
  set(BUILD_CPU_DEMOS OFF CACHE BOOL "Disable Bullet's CPU demos" FORCE)
  set(BUILD_OPENGL3_DEMOS OFF CACHE BOOL "Disable Bullet's OpenGL demos" FORCE)
  set(BUILD_EXTRAS OFF CACHE BOOL "Disable Bullet's extras" FORCE)
  set(BUILD_UNIT_TESTS OFF CACHE BOOL "Disable Bullet's tests" FORCE)
  set(BUILD_BULLET3 OFF CACHE BOOL "Disable the experimental Bullet 3 pipeline" FORCE)
  set(USE_GLUT OFF CACHE BOOL "Bullet is built without demos" FORCE)
  set(INSTALL_LIBS OFF CACHE BOOL "Do not install the bundled Bullet" FORCE)
  # MSVC: Bullet defaults to the static CRT, which does not match ours.
  set(USE_MSVC_RUNTIME_LIBRARY_DLL ON CACHE BOOL "Use the shared CRT in Bullet" FORCE)
  # Bullet 3.25 declares a minimum CMake version that CMake 4 rejects.
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
  lpg_engine_add_dependency_project(BULLET3 "${CMAKE_CURRENT_LIST_DIR}/bullet3" bullet3)

  if(NOT TARGET BulletDynamics)
    message(FATAL_ERROR "The Bullet subproject did not define its BulletDynamics target")
  endif()
  # Bullet's targets do not carry their own include directory.
  add_library(lpg_engine_dep_bullet3 INTERFACE)
  target_include_directories(lpg_engine_dep_bullet3 SYSTEM INTERFACE
      "${CMAKE_CURRENT_LIST_DIR}/bullet3/src")
  target_link_libraries(lpg_engine_dep_bullet3 INTERFACE BulletDynamics BulletCollision LinearMath)
endif()
