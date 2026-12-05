#include "codegen/regalloc.hpp"

#include <algorithm>
#include <limits>
#include <unordered_set>

namespace cppc {

namespace {

void run_linear_scan(std::vector<LiveInterval>& intervals, int num_regs,
                     std::vector<int>& out_phys_reg, std::vector<int>& out_used_regs) {
    std::sort(intervals.begin(), intervals.end(),
              [](const LiveInterval& a, const LiveInterval& b) {
                  if (a.start != b.start) return a.start < b.start;
                  if (a.end != b.end) return a.end < b.end;
                  return a.vreg_id < b.vreg_id;
              });

    struct ActiveEntry {
        uint32_t vreg_id;
        uint32_t end;
        int reg;
    };
    std::vector<ActiveEntry> active;
    std::vector<bool> reg_free(static_cast<size_t>(num_regs), true);
    std::vector<bool> reg_used(static_cast<size_t>(num_regs), false);

    auto sort_active = [&]() {
        std::sort(active.begin(), active.end(), [](const ActiveEntry& a, const ActiveEntry& b) {
            if (a.end != b.end) return a.end < b.end;
            return a.vreg_id < b.vreg_id;
        });
    };

    for (const auto& cur : intervals) {
        // Expire intervals that ended strictly before cur.start.
        size_t write_idx = 0;
        for (size_t i = 0; i < active.size(); ++i) {
            if (active[i].end < cur.start) {
                reg_free[static_cast<size_t>(active[i].reg)] = true;
            } else {
                active[write_idx++] = active[i];
            }
        }
        active.resize(write_idx);

        int chosen_reg = -1;
        for (int r = 0; r < num_regs; ++r) {
            if (reg_free[static_cast<size_t>(r)]) {
                chosen_reg = r;
                break;
            }
        }

        if (chosen_reg >= 0) {
            reg_free[static_cast<size_t>(chosen_reg)] = false;
            reg_used[static_cast<size_t>(chosen_reg)] = true;
            out_phys_reg[cur.vreg_id] = chosen_reg;
            active.push_back(ActiveEntry{cur.vreg_id, cur.end, chosen_reg});
            sort_active();
        } else if (!active.empty() && active.back().end > cur.end) {
            // Spill the active interval ending farthest in the future.
            ActiveEntry spilled = active.back();
            out_phys_reg[spilled.vreg_id] = -1;
            out_phys_reg[cur.vreg_id] = spilled.reg;
            active.back() = ActiveEntry{cur.vreg_id, cur.end, spilled.reg};
            sort_active();
        } else {
            out_phys_reg[cur.vreg_id] = -1;
        }
    }

    out_used_regs.clear();
    for (int r = 0; r < num_regs; ++r) {
        if (reg_used[static_cast<size_t>(r)]) {
            out_used_regs.push_back(r);
        }
    }
}

}  // namespace

RegAllocResult LinearScanRegAlloc::allocate(const IRFunction& fn) {
    RegAllocResult res;
    if (fn.next_vreg == 0) return res;

    res.vreg_phys_reg.assign(fn.next_vreg, -1);
    res.vreg_is_fp.assign(fn.next_vreg, false);
    res.vreg_defined.assign(fn.next_vreg, false);

    std::vector<uint32_t> int_start(fn.next_vreg, std::numeric_limits<uint32_t>::max());
    std::vector<uint32_t> int_end(fn.next_vreg, 0);

    for (const auto& p : fn.params) {
        if (p.vreg_id >= fn.next_vreg) continue;
        res.vreg_defined[p.vreg_id] = true;
        res.vreg_is_fp[p.vreg_id] = (p.type == IRType::F64);
        int_start[p.vreg_id] = 0;
        int_end[p.vreg_id] = 0;
    }

    const size_t n_blocks = fn.blocks.size();
    std::vector<uint32_t> block_start(n_blocks, 0);
    std::vector<uint32_t> block_end(n_blocks, 0);
    std::vector<std::unordered_set<uint32_t>> use_sets(n_blocks);
    std::vector<std::unordered_set<uint32_t>> def_sets(n_blocks);
    std::vector<std::vector<size_t>> succs(n_blocks);

    uint32_t pos = 1;
    for (size_t bi = 0; bi < n_blocks; ++bi) {
        const auto& bb = fn.blocks[bi];
        block_start[bi] = pos;
        for (const auto& inst : bb.insts) {
            uint32_t ipos = pos++;
            for (const auto& op : inst.operands) {
                if (!op.is_vreg() || op.vreg_id >= fn.next_vreg) continue;
                uint32_t u = op.vreg_id;
                if (!def_sets[bi].count(u)) {
                    use_sets[bi].insert(u);
                }
                int_start[u] = std::min(int_start[u], ipos);
                int_end[u] = std::max(int_end[u], ipos);
            }
            if (inst.dst_vreg >= 0 && static_cast<uint32_t>(inst.dst_vreg) < fn.next_vreg) {
                uint32_t d = static_cast<uint32_t>(inst.dst_vreg);
                def_sets[bi].insert(d);
                res.vreg_defined[d] = true;
                res.vreg_is_fp[d] = (inst.op != Opcode::Alloca && inst.type == IRType::F64);
                int_start[d] = std::min(int_start[d], ipos);
                int_end[d] = std::max(int_end[d], ipos);
            }
            if (inst.op == Opcode::Br && inst.target_true >= 0 &&
                static_cast<size_t>(inst.target_true) < n_blocks) {
                succs[bi].push_back(static_cast<size_t>(inst.target_true));
            } else if (inst.op == Opcode::CondBr) {
                if (inst.target_true >= 0 && static_cast<size_t>(inst.target_true) < n_blocks) {
                    succs[bi].push_back(static_cast<size_t>(inst.target_true));
                }
                if (inst.target_false >= 0 &&
                    static_cast<size_t>(inst.target_false) < n_blocks &&
                    inst.target_false != inst.target_true) {
                    succs[bi].push_back(static_cast<size_t>(inst.target_false));
                }
            }
        }
        block_end[bi] = (pos > block_start[bi]) ? (pos - 1) : block_start[bi];
    }

    // Backward CFG liveness dataflow fixed point
    std::vector<std::unordered_set<uint32_t>> live_in(n_blocks);
    std::vector<std::unordered_set<uint32_t>> live_out(n_blocks);
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t idx = n_blocks; idx > 0; --idx) {
            size_t b = idx - 1;
            std::unordered_set<uint32_t> new_out;
            for (size_t s : succs[b]) {
                new_out.insert(live_in[s].begin(), live_in[s].end());
            }
            std::unordered_set<uint32_t> new_in = use_sets[b];
            for (uint32_t v : new_out) {
                if (!def_sets[b].count(v)) {
                    new_in.insert(v);
                }
            }
            if (new_out != live_out[b] || new_in != live_in[b]) {
                live_out[b] = std::move(new_out);
                live_in[b] = std::move(new_in);
                changed = true;
            }
        }
    }

    for (size_t bi = 0; bi < n_blocks; ++bi) {
        for (uint32_t v : live_in[bi]) {
            if (!res.vreg_defined[v]) continue;
            int_start[v] = std::min(int_start[v], block_start[bi]);
            int_end[v] = std::max(int_end[v], block_end[bi]);
        }
        for (uint32_t v : live_out[bi]) {
            if (!res.vreg_defined[v]) continue;
            int_start[v] = std::min(int_start[v], block_start[bi]);
            int_end[v] = std::max(int_end[v], block_end[bi]);
        }
    }

    std::vector<LiveInterval> gpr_intervals;
    std::vector<LiveInterval> xmm_intervals;
    for (uint32_t v = 0; v < fn.next_vreg; ++v) {
        if (!res.vreg_defined[v]) continue;
        if (int_start[v] > int_end[v]) {
            int_start[v] = 0;
            int_end[v] = 0;
        }
        LiveInterval li{v, res.vreg_is_fp[v], int_start[v], int_end[v]};
        res.intervals.push_back(li);
        if (li.is_fp) {
            xmm_intervals.push_back(li);
        } else {
            gpr_intervals.push_back(li);
        }
    }

    std::sort(res.intervals.begin(), res.intervals.end(),
              [](const LiveInterval& a, const LiveInterval& b) {
                  if (a.start != b.start) return a.start < b.start;
                  if (a.end != b.end) return a.end < b.end;
                  return a.vreg_id < b.vreg_id;
              });

    run_linear_scan(gpr_intervals, kNumGprs, res.vreg_phys_reg, res.used_gprs);
    run_linear_scan(xmm_intervals, kNumXmms, res.vreg_phys_reg, res.used_xmms);

    return res;
}

}  // namespace cppc
