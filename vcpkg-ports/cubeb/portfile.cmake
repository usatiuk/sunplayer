vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO mozilla/cubeb
    REF a68c2574424a06f2058936b3e9aaca0c6cc655d3
    SHA512 cb04698aee6829f9c574a3ced80b231f5aee70d3f19de43e9660a6e8e50250fd9a9c6d0723d2e7d374dc3d5b4a1bad16a495134ca061a69beb374869b7199386
    HEAD_REF master
    PATCHES
        fix-install-interface.patch
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DBUILD_TESTS=OFF
        -DBUILD_TOOLS=OFF
        -DBUILD_RUST_LIBS=OFF
        -DBUNDLE_SPEEX=OFF
        -DLAZY_LOAD_LIBS=ON
        -DUSE_SANITIZERS=OFF
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/cubeb)
vcpkg_fixup_pkgconfig()
vcpkg_copy_pdbs()

file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
)

vcpkg_install_copyright(
    FILE_LIST
        "${SOURCE_PATH}/LICENSE"
        "${CMAKE_CURRENT_LIST_DIR}/speex-copyright"
)
