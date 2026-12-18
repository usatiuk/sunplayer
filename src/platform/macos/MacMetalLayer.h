#pragma once

class QRhiSwapChain;

// Called on the GUI thread before acquiring a drawable from a configured Metal swapchain.
void reconcileMacMetalLayer(QRhiSwapChain const& swapChain);