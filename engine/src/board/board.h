#pragma once

#include "core/types.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vf::wiki {
struct Wiki;
struct Index;
struct Row;
} // namespace vf::wiki

// Rows of the game's content as cards on maps, with arrows "this first" (ADR-095,
// docs/architecture/11-voxel-editor.md, "Доска"). A project says in a *.vfboard.toml which folder the rows
// are in and what their keys mean: quests in chapters, a tree of skills. The rows stay in the files the game
// reads; an edit replaces only the values that change, so comments and unknown keys stay.
namespace vf::board {

constexpr std::string_view kBoardExt = ".vfboard.toml";
constexpr usize kMaxRows = 5000, kMaxFields = 60, kMaxText = 20000;

// Link: ids of a section of the encyclopedia. Value: one of those that a field of it has ("items/tags").
enum class Kind : u8 { Text, Number, Flag, Link, Value };
constexpr usize kKindCount = 5;
const char* kind_name(Kind k);

struct Field {
    std::string id; // the key in the files
    std::string title;
    std::string part; // the heading it stands under
    Kind kind = Kind::Text;
    std::string to;    // Link, Value: section or section/field
    std::string count; // the key with how many of each
    u32 most = 1;      // values; more than one: a list
    bool task = false; // a row needs at least one of these
    std::string among; // section/field: the values have to be there ("recipes/makes": somebody makes it)
};

// The keys in the files that mean something to the map. Empty: the rows have no such thing.
struct Keys {
    std::string title, text, icon, order;
    std::string group, pos, after, any, optional, hidden, draft; // of rows
    std::string heading;                                         // of groups
    u32 after_most = 0;                                          // 0: as many as one likes
};

struct Setup {
    std::string title;
    std::string wiki;         // names and pictures, relative to the board
    std::string rows, groups; // folders
    std::string icons;        // section of the encyclopedia the icons are from
    Keys row, group;
    std::vector<Field> fields;
    const Field* find(std::string_view id) const;
};
[[nodiscard]] bool parse_board(std::string_view text, std::string_view path, Setup* out, std::string* error);

struct File {
    std::string name; // "main.toml"
    bool groups = false;
    std::string text;
    friend bool operator==(const File&, const File&) = default;
};
struct Row {
    std::string id;
    u32 file = 0, line = 0;
    std::map<std::string, std::vector<std::string>, std::less<>> values; // numbers and flags as text
    const std::string& get(std::string_view key) const;                  // the first value or ""
    const std::vector<std::string>& all(std::string_view key) const;
    bool flag(std::string_view key) const;
    f32 number(std::string_view key, usize i = 0) const;
};
// The files and what is in them, in the order of the files.
struct Content {
    std::vector<File> files;
    std::vector<Row> rows, groups;
    std::vector<std::string> errors; // two rows with one id
    const Row* find(std::string_view id) const;
    const Row* find_group(std::string_view id) const;
};
[[nodiscard]] bool read_content(std::vector<File> files, Content* out, std::string* error);

// What to write for a key; no value: the key goes.
using Changes = std::map<std::string, std::optional<std::string>, std::less<>>;
std::string literal(const std::string& text); // a TOML string
std::string literal(const std::vector<std::string>& list, bool quoted, bool array);
// Changes or adds a row or a group; a new one goes to the end of `file` ("" picks one by its group).
[[nodiscard]] bool edit(Content* c, bool group, const std::string& id, const Changes& changes,
                        const std::string& file, std::string* error);
[[nodiscard]] bool remove(Content* c, bool group, const std::string& id, std::string* error);
// Another id, with every `after` or group that names it.
[[nodiscard]] bool rename(const Setup& s, Content* c, bool group, const std::string& id,
                          const std::string& to, std::string* error);
bool valid_id(std::string_view id); // a-z, 0-9, _
std::string free_id(const Content& c, bool group, std::string_view start);
// Right of what it comes after, or under everything in its group; nothing else is there.
std::pair<f32, f32> free_place(const Setup& s, const Content& c, const std::string& group,
                               const std::vector<std::string>& after);

struct Problem {
    std::string row;  // or group; may be empty
    std::string what; // English with {} for `about`: people read it in their language
    std::string about;
    std::string text() const;
};
// `w`, `x`: the encyclopedia, may be null.
std::vector<Problem> check(const Setup& s, const Content& c, const wiki::Wiki* w, const wiki::Index* x);
// The entry of the encyclopedia a value goes to, null if there is none.
const wiki::Row* entry_of(const wiki::Index& x, std::string_view section, std::string_view value);
// All values of "section/field", sorted.
std::vector<std::string> values_of(const wiki::Index& x, std::string_view path);

} // namespace vf::board
