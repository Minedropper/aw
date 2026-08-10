# CarrierWave packaging: Windows installer, Linux .deb/.rpm/AppImage, macOS bundle.
#
# CPack drives the platform-native installers. The AppImage and the macOS
# universal binary are produced by the scripts in packaging/, which consume the
# staged install tree that `cmake --install` produces here.

include(GNUInstallDirs)

set(CPACK_PACKAGE_NAME              "CarrierWave")
set(CPACK_PACKAGE_VENDOR            "CarrierWave Systems")
set(CPACK_PACKAGE_VERSION           "${PROJECT_VERSION}")
set(CPACK_PACKAGE_VERSION_MAJOR     "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR     "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH     "${PROJECT_VERSION_PATCH}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL      "${PROJECT_HOMEPAGE_URL}")
set(CPACK_PACKAGE_CONTACT           "support@carrierwave.systems")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "CarrierWave")
set(CPACK_VERBATIM_VARIABLES        ON)

if(EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/README.md")
    set(CPACK_RESOURCE_FILE_README "${CMAKE_SOURCE_DIR}/README.md")
endif()

set(CPACK_SOURCE_IGNORE_FILES
    "/\\\\.git/" "/build.*/" "/\\\\.vscode/" "/\\\\.cache/" "\\\\.user$")

# Ship the SDK headers so third parties can build plugins against a release.
install(DIRECTORY "${CMAKE_SOURCE_DIR}/docs/"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}"
        OPTIONAL
        FILES_MATCHING PATTERN "*.md")

# ---------------------------------------------------------------- Windows
if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
    set(CPACK_NSIS_PACKAGE_NAME        "CarrierWave Broadcast Suite")
    set(CPACK_NSIS_DISPLAY_NAME        "CarrierWave Broadcast Suite ${PROJECT_VERSION}")
    set(CPACK_NSIS_HELP_LINK           "${PROJECT_HOMEPAGE_URL}")
    set(CPACK_NSIS_URL_INFO_ABOUT      "${PROJECT_HOMEPAGE_URL}")
    set(CPACK_NSIS_MODIFY_PATH         ON)
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    # A station upgrade must never leave a half-installed playout system behind.
    set(CPACK_NSIS_EXECUTABLES_DIRECTORY "bin")
    if(CW_BUILD_GUI)
        set(CPACK_NSIS_MENU_LINKS "bin/cw-studio.exe" "CarrierWave Studio")
        set(CPACK_PACKAGE_EXECUTABLES "cw-studio" "CarrierWave Studio")
    endif()

# ---------------------------------------------------------------- macOS
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop;TGZ")
    set(CPACK_DMG_VOLUME_NAME "CarrierWave ${PROJECT_VERSION}")
    set(CPACK_DMG_FORMAT      "UDZO")

# ---------------------------------------------------------------- Linux
else()
    set(CPACK_GENERATOR "DEB;TGZ")
    set(CPACK_DEBIAN_PACKAGE_SECTION     "sound")
    set(CPACK_DEBIAN_PACKAGE_PRIORITY    "optional")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER  "${CPACK_PACKAGE_CONTACT}")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS   ON)
    set(CPACK_DEBIAN_FILE_NAME           DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS     "libsqlite3-0")
    set(CPACK_DEBIAN_PACKAGE_RECOMMENDS  "libasound2, libpulse0")
    set(CPACK_DEBIAN_PACKAGE_SUGGESTS    "icecast2, ffmpeg")

    set(CPACK_RPM_PACKAGE_GROUP    "Applications/Multimedia")
    set(CPACK_RPM_PACKAGE_LICENSE  "Proprietary")
    set(CPACK_RPM_PACKAGE_REQUIRES "sqlite-libs")

    # systemd unit so a rack install survives a reboot without an operator.
    if(EXISTS "${CMAKE_SOURCE_DIR}/packaging/linux/cwd.service")
        install(FILES "${CMAKE_SOURCE_DIR}/packaging/linux/cwd.service"
                DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/system")
    endif()
endif()

include(CPack)
