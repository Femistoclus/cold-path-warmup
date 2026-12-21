#pragma once

#include <map>
#include <string>
#include <vector>

namespace coldpath::replay {

// Which cache lines of this binary a piece of code runs. Single-steps it: the trap flag raises SIGTRAP after every
// instruction. Linux x86-64 only, far too slow for a timed run.
class TCodeTrace
{
public:
    TCodeTrace();
    template <class F>
    void Record(F work)
    {
        Begin();
        work();
        End();
    }
    // Offset of each line from the start of the image and the number of records that ran it.
    void Save(const std::string& path) const;

private:
    static void Begin();
    void End();
    std::map<size_t, size_t> Lines_;
    size_t Records_ = 0;
};

// The lines run by at least 1% of the records, as addresses in this process.
std::vector<const void*> LoadCodeLines(const std::string& path);

} // namespace coldpath::replay
