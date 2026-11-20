#pragma once

#include <vulkan/vulkan_core.h>

namespace rsx::lsfg {

inline unsigned OutputMultiplier(const char* value) {
  if (value && value[0] >= '2' && value[0] <= '4' && value[1] == '\0')
    return static_cast<unsigned>(value[0] - '0');
  return 3;
}

template <typename PresentGenerated, typename PresentReal>
VkResult PresentOutputSequence(unsigned multiplier, PresentGenerated present_generated,
                               PresentReal present_real) {
  bool suboptimal = false;
  for (unsigned index = 0; index < multiplier - 1; ++index) {
    const VkResult result = present_generated(index);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) return result;
    suboptimal |= result == VK_SUBOPTIMAL_KHR;
  }
  const VkResult result = present_real();
  return result == VK_SUCCESS && suboptimal ? VK_SUBOPTIMAL_KHR : result;
}

}  // namespace rsx::lsfg
