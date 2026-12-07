#pragma once

#include "RigDocument.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aerig
{
enum class CommandResult
{
    Applied,
    NoChange,
    Rejected,
};

struct DocumentCommand
{
    std::string label;
    // Edit the draft during the call and return Applied to commit a change.
    // References to the draft and its contents are valid only during the call.
    std::function<CommandResult(RigDocument&)> apply;
};

// Owned by one editing session. Calls on an instance are externally serialized.
class DocumentHistory
{
public:
    explicit DocumentHistory(RigDocument initial = {}, std::size_t undoLimit = 64);
    DocumentHistory(const DocumentHistory&) = delete;
    DocumentHistory& operator=(const DocumentHistory&) = delete;

    // Reacquire this view and the labels after a history mutation.
    const RigDocument& Document() const noexcept;
    bool CanUndo() const noexcept;
    bool CanRedo() const noexcept;
    std::string_view UndoLabel() const noexcept;
    std::string_view RedoLabel() const noexcept;

    // Failed or throwing commands leave the document and its history intact.
    // Calls to mutate history from inside a command are rejected.
    CommandResult Execute(DocumentCommand command);
    bool Undo() noexcept;
    bool Redo() noexcept;

private:
    struct State
    {
        RigDocument document;
        std::string incomingLabel;
    };

    std::vector<State> states_;
    std::size_t cursor_ = 0;
    std::size_t undoLimit_;
    bool executing_ = false;
};
} // namespace aerig
