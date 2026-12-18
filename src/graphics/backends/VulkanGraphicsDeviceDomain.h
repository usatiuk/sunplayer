#pragma once

#include <memory>
#include <span>

class GraphicsDeviceDomain;
class QVersionNumber;
class QWindow;
struct VkSurfaceFormatKHR;

bool supportsWaylandHdr10(std::span<VkSurfaceFormatKHR const> formats, QVersionNumber const& qtVersion);
std::unique_ptr<GraphicsDeviceDomain> createVulkanGraphicsDeviceDomain(QWindow& window);
