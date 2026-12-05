#include "ir/ir.hpp"

namespace cppc {

uint32_t IRFunction::add_block(std::string label) {
    uint32_t id = static_cast<uint32_t>(blocks.size());
    blocks.push_back(BasicBlock{id, std::move(label), {}});
    return id;
}

}  // namespace cppc
