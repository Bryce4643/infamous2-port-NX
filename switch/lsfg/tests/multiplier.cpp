#include "../output_sequence.h"
#include <algorithm>
#include <cassert>
#include <vector>

int main() {
  using namespace rsx::lsfg;
  assert(OutputMultiplier(nullptr) == 3);
  assert(OutputMultiplier("2") == 2 && OutputMultiplier("3") == 3 && OutputMultiplier("4") == 4);
  for (const char* bad : {"", "0", "5", "-1", "44", "3x"}) assert(OutputMultiplier(bad) == 3);
  for (unsigned multiplier = 2; multiplier <= 4; ++multiplier) {
    for (unsigned fail = 0; fail <= multiplier; ++fail) {
      for (unsigned suboptimal = 0; suboptimal <= multiplier; ++suboptimal) {
        std::vector<unsigned> seen;
        unsigned real = 0;
        auto result_at = [&](unsigned index) {
          if (index == fail) return VK_ERROR_OUT_OF_DATE_KHR;
          return index == suboptimal ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
        };
        VkResult status = PresentOutputSequence(multiplier,
            [&](unsigned index) { seen.push_back(index); return result_at(index); },
            [&]() { ++real; return result_at(multiplier - 1); });
        const unsigned count = std::min(fail + 1, multiplier - 1);
        assert(seen.size() == count);
        for (unsigned i = 0; i < count; ++i) assert(seen[i] == i);
        assert(real == unsigned(fail >= multiplier - 1));
        const VkResult expected = fail < multiplier ? VK_ERROR_OUT_OF_DATE_KHR :
                                  suboptimal < multiplier ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
        assert(status == expected);
      }
    }
  }
}
