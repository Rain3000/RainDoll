#include <doctest.h>

#include "DocumentHistory.h"
#include "DocumentSerialization.h"

#include <cstddef>
#include <ostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace aerig;

namespace
{
static_assert(std::is_same_v<decltype(std::declval<DocumentHistory&>().Document()), const RigDocument&>);

DocumentCommand SetRed(std::string label, float red)
{
    return {std::move(label), [red](RigDocument& document) {
        if (document.color.r == red)
        {
            return CommandResult::NoChange;
        }
        document.color.r = red;
        return CommandResult::Applied;
    }};
}

std::vector<std::byte> Serialized(const RigDocument& document)
{
    auto bytes = SerializeDocument(document);
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}
} // namespace

TEST_CASE("A new document history starts with the supplied state and no commands")
{
    RigDocument initial;
    initial.color.r = 0.25f;
    DocumentHistory history(initial);
    initial.color.r = 0.5f;

    CHECK(history.Document().color.r == 0.25f);
    CHECK_FALSE(history.CanUndo());
    CHECK_FALSE(history.CanRedo());
    CHECK(history.UndoLabel().empty());
    CHECK(history.RedoLabel().empty());
    CHECK_FALSE(history.Undo());
    CHECK_FALSE(history.Redo());
}

TEST_CASE("One command restores a complete edit to the rig and its animation")
{
    RigDocument initial;
    initial.bones.push_back({1, "Root"});
    Mesh& mesh = initial.meshes.emplace_back();
    mesh.name = "Sleeve";
    mesh.vertices.emplace_back().weights[0] = {1, 1.0f};
    auto& clip = initial.animations.emplace_back();
    clip.name = "Wave";
    clip.durationSeconds = 2.0;
    auto& track = clip.boneTracks.emplace_back();
    track.boneId = 1;
    track.rotationRadians = {{0.0, 0.0f}, {2.0, 1.0f}};

    const auto before = Serialized(initial);
    DocumentHistory history(std::move(initial));

    const auto result = history.Execute({"Adjust sleeve rig", [](RigDocument& document) {
        document.color = {0.25f, 0.5f, 0.75f, 1.0f};
        document.bones.front().bindTransform.rotationRadians = 0.5f;
        document.meshes.front().vertices.front().position = {4.0f, 8.0f};
        document.animations.front().boneTracks.front().rotationRadians.back().value = 2.0f;
        return CommandResult::Applied;
    }});
    REQUIRE(result == CommandResult::Applied);
    const auto& edited = history.Document();
    CHECK(edited.color.r == 0.25f);
    CHECK(edited.bones.front().bindTransform.rotationRadians == 0.5f);
    CHECK(edited.meshes.front().vertices.front().position.y == 8.0f);
    CHECK(edited.animations.front().boneTracks.front().rotationRadians.back().value == 2.0f);
    const auto after = Serialized(edited);
    CHECK(before != after);

    REQUIRE(history.Undo());
    CHECK(Serialized(history.Document()) == before);
    CHECK_FALSE(history.CanUndo());
    CHECK(history.RedoLabel() == "Adjust sleeve rig");
    REQUIRE(history.Redo());
    CHECK(Serialized(history.Document()) == after);
    CHECK_FALSE(history.CanRedo());
    CHECK(history.UndoLabel() == "Adjust sleeve rig");
}

TEST_CASE("Undo and redo keep command order without rerunning their callbacks")
{
    DocumentHistory history;
    int invocations = 0;
    const auto first = history.Execute({"Add first bone", [&invocations](RigDocument& document) {
        ++invocations;
        document.bones.push_back({static_cast<BoneId>(invocations), "Root"});
        return CommandResult::Applied;
    }});
    REQUIRE(first == CommandResult::Applied);
    REQUIRE(history.Execute(SetRed("Change red channel", 0.5f)) == CommandResult::Applied);

    CHECK(history.UndoLabel() == "Change red channel");
    REQUIRE(history.Undo());
    CHECK(history.UndoLabel() == "Add first bone");
    CHECK(history.RedoLabel() == "Change red channel");
    CHECK(history.Document().bones.size() == 1);
    CHECK(history.Document().color.r == kDefaultColor.r);
    REQUIRE(history.Undo());
    CHECK(history.Document().bones.empty());
    CHECK(history.RedoLabel() == "Add first bone");
    REQUIRE(history.Redo());
    REQUIRE(history.Document().bones.size() == 1);
    CHECK(history.Document().bones.front().id == 1);
    CHECK(history.RedoLabel() == "Change red channel");
    REQUIRE(history.Redo());
    CHECK(history.Document().color.r == 0.5f);
    CHECK(invocations == 1);
}

TEST_CASE("Uncommitted command outcomes preserve the current state and redo history")
{
    DocumentHistory history;
    REQUIRE(history.Execute(SetRed("First color", 0.25f)) == CommandResult::Applied);
    REQUIRE(history.Execute(SetRed("Second color", 0.5f)) == CommandResult::Applied);
    REQUIRE(history.Undo());
    const auto before = Serialized(history.Document());

    SUBCASE("A no-op may discard a changed draft")
    {
        const auto result = history.Execute({"No change", [](RigDocument& document) {
            document.color.r = 0.75f;
            return CommandResult::NoChange;
        }});
        CHECK(result == CommandResult::NoChange);
    }
    SUBCASE("A rejected command may discard a changed draft")
    {
        const auto result = history.Execute({"Invalid edit", [](RigDocument& document) {
            document.bones.push_back({1, "Uncommitted"});
            return CommandResult::Rejected;
        }});
        CHECK(result == CommandResult::Rejected);
    }
    SUBCASE("A command exception propagates and discards the changed draft")
    {
        const DocumentCommand failing{"Fail", [](RigDocument& document) -> CommandResult {
            document.meshes.emplace_back();
            throw std::runtime_error("Command failed");
        }};
        CHECK_THROWS_AS(history.Execute(failing), std::runtime_error);
    }
    SUBCASE("A command with no callback is rejected")
    {
        const DocumentCommand empty{"Empty command", {}};
        CHECK(history.Execute(empty) == CommandResult::Rejected);
    }

    CHECK(Serialized(history.Document()) == before);
    CHECK(history.CanUndo());
    CHECK(history.CanRedo());
    CHECK(history.UndoLabel() == "First color");
    CHECK(history.RedoLabel() == "Second color");
    REQUIRE(history.Redo());
    CHECK(history.Document().color.r == 0.5f);
    CHECK(history.Execute(SetRed("Third color", 0.75f)) == CommandResult::Applied);
}

TEST_CASE("A successful command after undo abandons the former redo branch")
{
    DocumentHistory history;
    REQUIRE(history.Execute(SetRed("First color", 0.25f)) == CommandResult::Applied);
    REQUIRE(history.Execute(SetRed("Former branch", 0.5f)) == CommandResult::Applied);
    REQUIRE(history.Undo());
    REQUIRE(history.Execute(SetRed("New branch", 0.75f)) == CommandResult::Applied);
    CHECK_FALSE(history.CanRedo());
    CHECK(history.RedoLabel().empty());
    CHECK_FALSE(history.Redo());
    CHECK(history.Document().color.r == 0.75f);
    CHECK(history.UndoLabel() == "New branch");
    REQUIRE(history.Undo());
    CHECK(history.Document().color.r == 0.25f);
    CHECK(history.RedoLabel() == "New branch");
    REQUIRE(history.Redo());
    CHECK(history.Document().color.r == 0.75f);
}

TEST_CASE("A history limit evicts the oldest commands and can disable undo")
{
    SUBCASE("Two retained commands")
    {
        DocumentHistory history(RigDocument{}, 2);
        REQUIRE(history.Execute(SetRed("First", 0.25f)) == CommandResult::Applied);
        REQUIRE(history.Execute(SetRed("Second", 0.5f)) == CommandResult::Applied);
        REQUIRE(history.Execute(SetRed("Third", 0.75f)) == CommandResult::Applied);

        REQUIRE(history.Undo());
        CHECK(history.Document().color.r == 0.5f);
        REQUIRE(history.Undo());
        CHECK(history.Document().color.r == 0.25f);
        CHECK_FALSE(history.CanUndo());
        CHECK_FALSE(history.Undo());
        CHECK(history.UndoLabel().empty());
        CHECK(history.RedoLabel() == "Second");
        REQUIRE(history.Redo());
        CHECK(history.Document().color.r == 0.5f);
        REQUIRE(history.Redo());
        CHECK(history.Document().color.r == 0.75f);
        CHECK_FALSE(history.CanRedo());
    }
    SUBCASE("No retained commands")
    {
        DocumentHistory history(RigDocument{}, 0);
        REQUIRE(history.Execute(SetRed("Immediate change", 0.25f)) == CommandResult::Applied);
        CHECK(history.Document().color.r == 0.25f);
        CHECK_FALSE(history.CanUndo());
        CHECK_FALSE(history.CanRedo());
        CHECK_FALSE(history.Undo());
        CHECK_FALSE(history.Redo());
    }
}

TEST_CASE("A command cannot reenter mutation on its active history")
{
    DocumentHistory history;
    REQUIRE(history.Execute(SetRed("First", 0.25f)) == CommandResult::Applied);
    REQUIRE(history.Execute(SetRed("Second", 0.5f)) == CommandResult::Applied);
    REQUIRE(history.Undo());
    bool nestedRan = false;

    const auto result = history.Execute({"Outer command", [&](RigDocument& draft) {
        draft.color.r = 0.75f;
        CHECK(history.Document().color.r == 0.25f);
        CHECK(history.CanUndo());
        CHECK(history.CanRedo());
        CHECK_FALSE(history.Undo());
        CHECK_FALSE(history.Redo());
        const auto nested = history.Execute({"Inner command", [&](RigDocument&) {
            nestedRan = true;
            return CommandResult::Applied;
        }});
        CHECK(nested == CommandResult::Rejected);
        return CommandResult::Applied;
    }});

    REQUIRE(result == CommandResult::Applied);
    CHECK_FALSE(nestedRan);
    CHECK(history.Document().color.r == 0.75f);
    CHECK(history.UndoLabel() == "Outer command");
    REQUIRE(history.Undo());
    CHECK(history.Document().color.r == 0.25f);
    CHECK(history.RedoLabel() == "Outer command");
}
