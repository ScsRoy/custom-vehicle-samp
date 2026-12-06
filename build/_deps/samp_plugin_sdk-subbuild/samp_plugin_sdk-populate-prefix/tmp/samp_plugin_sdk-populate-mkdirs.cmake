# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-src")
  file(MAKE_DIRECTORY "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-src")
endif()
file(MAKE_DIRECTORY
  "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-build"
  "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix"
  "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix/tmp"
  "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix/src/samp_plugin_sdk-populate-stamp"
  "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix/src"
  "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix/src/samp_plugin_sdk-populate-stamp"
)

set(configSubDirs Debug)
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix/src/samp_plugin_sdk-populate-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "E:/DocSli/Build ASI/build/_deps/samp_plugin_sdk-subbuild/samp_plugin_sdk-populate-prefix/src/samp_plugin_sdk-populate-stamp${cfgdir}") # cfgdir has leading slash
endif()
