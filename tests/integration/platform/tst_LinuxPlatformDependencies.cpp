#include <QtTest>

#include <array>

#include <QVersionNumber>
#include <QtWaylandClient/private/qwaylandwindow_p.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <vulkan/vulkan.h>
#include <wayland-client.h>
#include <xf86drm.h>

#include "graphics/backends/VulkanGraphicsDeviceDomain.h"

class LinuxPlatformDependenciesTest final : public QObject {
    Q_OBJECT

  private slots:
    void publicApisLinkWithoutOpeningNativeResources();
    void hdr10RequiresPassThroughOnQrhisFirstChoice();
};

void LinuxPlatformDependenciesTest::publicApisLinkWithoutOpeningNativeResources() {
    auto volatile vulkanLoaderFunction = &vkGetInstanceProcAddr;
    auto volatile waylandConnectFunction = &wl_display_connect;
    auto volatile vaDisplayFunction = &vaGetDisplayDRM;
    auto volatile drmDevicesFunction = &drmGetDevices2;

    QVERIFY(vulkanLoaderFunction != nullptr);
    QVERIFY(waylandConnectFunction != nullptr);
    QVERIFY(vaDisplayFunction != nullptr);
    QVERIFY(drmDevicesFunction != nullptr);
}

void LinuxPlatformDependenciesTest::hdr10RequiresPassThroughOnQrhisFirstChoice() {
    constexpr VkSurfaceFormatKHR hdrB{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
    constexpr VkSurfaceFormatKHR hdrR{VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
    constexpr VkSurfaceFormatKHR passB{hdrB.format, VK_COLOR_SPACE_PASS_THROUGH_EXT};
    constexpr VkSurfaceFormatKHR passR{hdrR.format, VK_COLOR_SPACE_PASS_THROUGH_EXT};
    for (QVersionNumber const& qt : {QVersionNumber(6, 10, 2), QVersionNumber(6, 11, 0)}) {
        QVERIFY(supportsWaylandHdr10(std::array{passR, hdrR}, qt));
        QVERIFY(!supportsWaylandHdr10(std::array{hdrR, hdrB, passB}, qt));
        QVERIFY(supportsWaylandHdr10(std::array{hdrB, hdrR, passB}, qt));
    }
    for (QVersionNumber const& qt : {QVersionNumber(6, 11, 1), QVersionNumber(6, 12, 1)}) {
        QVERIFY(!supportsWaylandHdr10(std::array{hdrR, passR}, qt));
        QVERIFY(supportsWaylandHdr10(std::array{hdrR, hdrB, passB}, qt));
        QVERIFY(!supportsWaylandHdr10(std::array{hdrB, passR}, qt));
    }
}

QTEST_APPLESS_MAIN(LinuxPlatformDependenciesTest)
#include "tst_LinuxPlatformDependencies.moc"
