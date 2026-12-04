# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

include(${CMAKE_CURRENT_LIST_DIR}/QoreInstallRelativeDir.cmake)

# Generate separate build-tree and installed SDK exports. Build-tree paths must
# not be embedded in the installed file, even inside inactive CMake branches.
# Sets _out_var to the value that the installed QoreConfig.cmake gives an absolute install directory: below the
# configured prefix, the path below the prefix that the installed file computes from its location (qore#7849)
function(_qore_config_install_path _out_var _dir)
    if (QORE_CONFIG_RELOCATABLE)
        qore_install_relative_dir(_qore_rel "${_dir}")
        if (NOT IS_ABSOLUTE "${_qore_rel}")
            set(${_out_var} "\${_qore_install_prefix}/${_qore_rel}" PARENT_SCOPE)
            return()
        endif()
    endif()
    set(${_out_var} "${_dir}" PARENT_SCOPE)
endfunction()

# Sets the QORE_CONFIG_* variables of QoreConfig.cmake.in: the absolute paths for the build tree's file; for the
# installed file (_installed TRUE), paths that follow the location of the installed file (qore#7849)
macro(_qore_config_set_paths _installed)
    set(QORE_CONFIG_PREFIX_SETUP "")
    set(QORE_CONFIG_RELOCATABLE FALSE)
    if (${_installed} AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
        # QoreConfig.cmake is installed in <libdir>/cmake/Qore: the prefix is one ".." above it for each component of
        # that relative path; it is computed from the relative directory alone, as the configured prefix can be empty
        # (installed at the root, or staged with DESTDIR), which file(RELATIVE_PATH) does not accept
        string(REGEX REPLACE "/+$" "" _qore_config_rel_dir "${CMAKE_INSTALL_LIBDIR}/cmake/Qore")
        string(REGEX REPLACE "/+" ";" _qore_config_rel_parts "${_qore_config_rel_dir}")
        list(REMOVE_ITEM _qore_config_rel_parts "" ".")
        # a library directory that leaves its parent ("..") cannot be followed back: the installed file keeps the
        # absolute paths of the configured prefix then
        if (NOT ".." IN_LIST _qore_config_rel_parts)
            list(LENGTH _qore_config_rel_parts _qore_config_depth)
            set(_qore_config_to_prefix "")
            foreach(_qore_config_part IN LISTS _qore_config_rel_parts)
                string(APPEND _qore_config_to_prefix "../")
            endforeach()
            set(QORE_CONFIG_PREFIX_SETUP
                "get_filename_component(_qore_install_prefix \"\${CMAKE_CURRENT_LIST_DIR}/${_qore_config_to_prefix}\" ABSOLUTE)")
            # Loaded through a linked directory, the prefix above the path it was loaded through can lack the
            # installation (Fedora's /lib64 is a link to usr/lib64, so /lib64/cmake/Qore gives "/"); then the prefix
            # is the first one that has Qore's headers when the links of the file's directory or of one of its parents
            # are resolved and the remaining ".." steps are applied to the real directory (qore#8403).  The prefix
            # above the path it was loaded through stays first: a link below the prefix (lib -> arch/lib) must not
            # move it into the link's target.
            qore_install_relative_dir(_qore_config_rel_include "${CMAKE_INSTALL_FULL_INCLUDEDIR}")
            if (NOT IS_ABSOLUTE "${_qore_config_rel_include}")
                set(_qore_config_steps "")
                set(_qore_config_head "${_qore_config_to_prefix}")
                set(_qore_config_tail "")
                foreach(_qore_config_part RANGE ${_qore_config_depth})
                    if (_qore_config_head STREQUAL "")
                        set(_qore_config_head ".")
                    endif()
                    string(APPEND _qore_config_steps " \"${_qore_config_head}|${_qore_config_tail}\"")
                    string(REGEX REPLACE "^[.][.]/" "" _qore_config_head "${_qore_config_head}")
                    if (_qore_config_head STREQUAL ".")
                        set(_qore_config_head "")
                    endif()
                    string(APPEND _qore_config_tail "../")
                endforeach()
                string(APPEND QORE_CONFIG_PREFIX_SETUP "
set(_qore_config_header \"${_qore_config_rel_include}/qore/Qore.h\")
if (NOT EXISTS \"\${_qore_install_prefix}/\${_qore_config_header}\")
    foreach(_qore_config_step IN ITEMS${_qore_config_steps})
        string(REPLACE \"|\" \";\" _qore_config_step \"\${_qore_config_step}\")
        list(GET _qore_config_step 0 _qore_config_head)
        list(GET _qore_config_step 1 _qore_config_tail)
        get_filename_component(_qore_config_dir \"\${CMAKE_CURRENT_LIST_DIR}/\${_qore_config_head}\" ABSOLUTE)
        get_filename_component(_qore_config_dir \"\${_qore_config_dir}\" REALPATH)
        get_filename_component(_qore_config_dir \"\${_qore_config_dir}/\${_qore_config_tail}\" ABSOLUTE)
        if (EXISTS \"\${_qore_config_dir}/\${_qore_config_header}\")
            set(_qore_install_prefix \"\${_qore_config_dir}\")
            break()
        endif()
    endforeach()
endif()
unset(_qore_config_header)
unset(_qore_config_step)
unset(_qore_config_head)
unset(_qore_config_tail)
unset(_qore_config_dir)")
            endif()
            set(QORE_CONFIG_RELOCATABLE TRUE)
        endif()
    endif()
    _qore_config_install_path(QORE_CONFIG_INCLUDEDIR "${CMAKE_INSTALL_FULL_INCLUDEDIR}")
    _qore_config_install_path(QORE_CONFIG_LIBDIR "${CMAKE_INSTALL_FULL_LIBDIR}")
    _qore_config_install_path(QORE_CONFIG_DATADIR "${CMAKE_INSTALL_FULL_DATADIR}")
    _qore_config_install_path(QORE_CONFIG_BINDIR "${CMAKE_INSTALL_FULL_BINDIR}")
    _qore_config_install_path(QORE_CONFIG_MODULE_DIR "${MODULE_DIR}")
    _qore_config_install_path(QORE_CONFIG_USER_MODULE_DIR "${USER_MODULE_DIR}")
    _qore_config_install_path(QORE_CONFIG_USER_MODULE_VER_DIR "${USER_MODULE_VER_DIR}")
    _qore_config_install_path(QORE_CONFIG_CATALOG_DIR "${QORE_CATALOG_DIR}")
    if (QORE_CONFIG_RELOCATABLE)
        set(QORE_CONFIG_PREFIX "\${_qore_install_prefix}")
    else()
        set(QORE_CONFIG_PREFIX "${myprefix}")
    endif()
endmacro()

function(qore_configure_package_configs)
    set(_templates "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    configure_file("${_templates}/QoreBuildTree.cmake.in"
        "${CMAKE_BINARY_DIR}/cmake/QoreBuildTree.cmake" @ONLY)
    # a build tree loaded from another path is reported as not found, with the reason (see QoreBuildTree.cmake.in)
    set(QORE_CONFIG_BUILD_TREE_SETUP
        "include(\"\${CMAKE_CURRENT_LIST_DIR}/QoreBuildTree.cmake\")
if (_qore_build_tree_moved)
    set(QORE_FOUND 0)
    set(Qore_FOUND FALSE)
    set(Qore_NOT_FOUND_MESSAGE \"\${_qore_build_tree_moved_message}\")
    return()
endif()")
    _qore_config_set_paths(FALSE)
    configure_file("${_templates}/QoreConfig.cmake.in"
        "${CMAKE_BINARY_DIR}/cmake/QoreConfig.cmake" @ONLY)
    set(QORE_CONFIG_BUILD_TREE_SETUP "")
    _qore_config_set_paths(TRUE)
    configure_file("${_templates}/QoreConfig.cmake.in"
        "${CMAKE_BINARY_DIR}/cmake/install/QoreConfig.cmake" @ONLY)
endfunction()
