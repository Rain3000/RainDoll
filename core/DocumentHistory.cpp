#include "DocumentHistory.h"

#include <type_traits>
#include <utility>

namespace aerig
{
namespace
{
class ExecutionGuard
{
public:
    explicit ExecutionGuard(bool& executing) : executing_(executing)
    {
        executing_ = true;
    }

    ~ExecutionGuard() { executing_ = false; }
    ExecutionGuard(const ExecutionGuard&) = delete;
    ExecutionGuard& operator=(const ExecutionGuard&) = delete;

private:
    bool& executing_;
};
} // namespace

DocumentHistory::DocumentHistory(RigDocument initial, std::size_t undoLimit)
    : undoLimit_(undoLimit)
{
    states_.push_back({std::move(initial), {}});
}

const RigDocument& DocumentHistory::Document() const noexcept
{
    return states_[cursor_].document;
}

bool DocumentHistory::CanUndo() const noexcept
{
    return cursor_ > 0;
}

bool DocumentHistory::CanRedo() const noexcept
{
    return cursor_ + 1 < states_.size();
}

std::string_view DocumentHistory::UndoLabel() const noexcept
{
    return CanUndo() ? std::string_view(states_[cursor_].incomingLabel) : std::string_view{};
}

std::string_view DocumentHistory::RedoLabel() const noexcept
{
    return CanRedo() ? std::string_view(states_[cursor_ + 1].incomingLabel) : std::string_view{};
}

CommandResult DocumentHistory::Execute(DocumentCommand command)
{
    if (executing_ || !command.apply)
    {
        return CommandResult::Rejected;
    }
    const ExecutionGuard guard(executing_);

    State draft{Document(), std::move(command.label)};
    const CommandResult result = command.apply(draft.document);
    if (result != CommandResult::Applied)
    {
        return result;
    }

    // Append before removing the redo branch. Once the append succeeds, the
    // remaining changes only move records and update the cursor.
    static_assert(std::is_nothrow_move_constructible_v<State>);
    static_assert(std::is_nothrow_move_assignable_v<State>);
    const std::size_t next = cursor_ + 1;
    states_.push_back(std::move(draft));
    states_.erase(states_.begin() + static_cast<std::ptrdiff_t>(next), states_.end() - 1);
    cursor_ = next;

    if (cursor_ > undoLimit_)
    {
        states_.erase(states_.begin());
        --cursor_;
    }
    return CommandResult::Applied;
}

bool DocumentHistory::Undo() noexcept
{
    if (executing_ || !CanUndo())
    {
        return false;
    }
    --cursor_;
    return true;
}

bool DocumentHistory::Redo() noexcept
{
    if (executing_ || !CanRedo())
    {
        return false;
    }
    ++cursor_;
    return true;
}
} // namespace aerig
