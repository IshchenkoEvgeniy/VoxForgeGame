#pragma once

#include "core/types.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The encyclopedia of a project: everything there is in the game or is going to be, in sections the project
// chooses (ADR-090, docs/architecture/11-voxel-editor.md, "Энциклопедия"). One text file, *.vfwiki.toml.
// A section may name files of the game's content: their tables become entries by themselves, and the file
// keeps only what people add to them.
namespace vf::wiki {

constexpr std::string_view kWikiExt = ".vfwiki.toml";
constexpr usize kMaxEntries = 5000, kMaxSections = 100, kMaxFields = 60, kMaxValues = 200;
constexpr usize kMaxTitle = 400, kMaxText = 20000, kMaxValue = 2000; // bytes

enum class Status : u8 { Idea, Planned, InGame };
constexpr usize kStatusCount = 3;
const char* status_name(Status s); // idea, planned, in_game
bool parse_status(std::string_view s, Status* out);

// Grid: every value is a row of cells, '.' an empty one, 1-9 a value of the first link field besides
// `inside`.
enum class Kind : u8 { Text, Number, Link, Grid };
constexpr usize kKindCount = 4;
const char* kind_name(Kind k); // text, number, link, grid
bool parse_kind(std::string_view s, Kind* out);

struct Field {
    std::string id, title;
    Kind kind = Kind::Text;
    std::string to; // Link: id of the section its values are in
    // In the content files; empty: the id. "surface.state" goes into tables and lists; several keys with
    // spaces between them are one field.
    std::string key;
    bool optional = false; // wiki.check does not ask for it
    std::string back;      // Link: what it is called from the other side: "grows in"
    bool filter = false;   // the page offers to choose by it, a link on both sides
    std::map<std::string, std::string, std::less<>> names; // value -> how people read it
    const std::string& data_key() const { return key.empty() ? id : key; }
    friend bool operator==(const Field&, const Field&) = default;
};

// Entries that belong together inside a section. `match`: ids that are in it by themselves, one '*' each.
struct Group {
    std::string id, title;
    std::vector<std::string> match;
    friend bool operator==(const Group&, const Group&) = default;
};

struct Section {
    std::string id, title;
    std::vector<Field> fields;
    // Files of the game, relative to the encyclopedia, one '*' in the name. Every table is an entry.
    std::vector<std::string> source;
    std::vector<std::string> more; // tables here add values to the entries of the same id
    std::string list;              // the entries are in this list of tables, named by `name`
    // For entries without a `name`: a link field, whose target gives the title, or a section, whose entry of
    // the same id does. picture_from: a link field, for entries without a picture.
    std::string title_from, picture_from;
    std::vector<Group> groups;
    // A link field: the entries are shown inside the entry it goes to (a recipe in what it makes), not as a
    // section of their own.
    std::string inside;
    bool variants = false;             // den_1, den_2... are one entry
    std::vector<std::string> pictures; // folders with <name>.png or <name>.vfmodel.toml, content packs
    const Field* find(std::string_view field) const;
    friend bool operator==(const Section&, const Section&) = default;
};

using Values = std::map<std::string, std::vector<std::string>, std::less<>>;

struct Entry { // what people wrote; about something in the content it may be next to nothing
    std::string section, id;
    std::string title; // empty: from the content
    Status status = Status::Idea;
    std::string text;
    Values fields;
    std::vector<std::string> links; // "section/id"
    std::vector<std::string> cards; // of the plan
    std::string picture;            // a .png or .vfmodel.toml, relative to the encyclopedia
    std::string group;              // of the section; empty: by its `match`
    // Ids of the section, one '*' each: they are shown inside this entry (the leaves of an oak), and links
    // to such an id that has no entry come here.
    std::vector<std::string> parts;
    std::string changed; // "2026-12-25", written by wiki.set
    friend bool operator==(const Entry&, const Entry&) = default;
};

struct Wiki {
    std::string title;
    std::string plan; // the plan of the project, relative to the encyclopedia
    std::vector<Section> sections;
    std::vector<Entry> entries;
    const Section* find_section(std::string_view id) const;
    const Entry* find(std::string_view section, std::string_view id) const;
    Entry* find(std::string_view section, std::string_view id) {
        return const_cast<Entry*>(std::as_const(*this).find(section, id));
    }
    friend bool operator==(const Wiki&, const Wiki&) = default;
};

bool valid_id(std::string_view id);
bool matches(std::string_view pattern, std::string_view id); // at most one '*'
[[nodiscard]] bool validate(const Wiki& w, std::string* error);
[[nodiscard]] bool parse_wiki(std::string_view text, std::string_view path, Wiki* out, std::string* error);
std::string wiki_to_toml(const Wiki& w); // stable: the same encyclopedia gives the same text

// Gives an entry another id, and everything that refers to it.
void rename_entry(Wiki* w, const std::string& section, const std::string& id, const std::string& to);
// Removes an entry with the references to it.
void remove_entry(Wiki* w, const std::string& section, const std::string& id);

// ---- the content of the game ----

struct DataEntry {
    std::string id;
    std::string file; // as the source names it
    u32 line = 0;
    u32 variants = 1;
    Values values; // tables and lists are flattened: "textures.side"
    const std::vector<std::string>* get(std::string_view key) const;
    std::vector<std::string> get_all(std::string_view keys) const; // several with spaces between them
};
struct Data {
    std::map<std::string, std::vector<DataEntry>, std::less<>> sections; // by section id
    std::vector<std::string> errors;                                     // files that cannot be read
};
// Adds the tables of one content file to the entries of a section. `more`: only to those there are.
void read_data(const Section& s, std::string_view text, const std::string& file, bool more, Data* out);

// ---- both together ----

struct Row { // an entry as it is shown
    const Section* section = nullptr;
    const Entry* entry = nullptr;    // written by people, may be null
    const DataEntry* data = nullptr; // in the game, may be null
    std::string_view id;
    std::string title;
    Status status = Status::Idea;
    std::string key() const { return section->id + "/" + std::string(id); }
    std::string_view text() const; // of people, or `about` of the content
    i32 group = -1;                // in section->groups; of a part: that of the whole
    i32 whole = -1;                // the row it is a part of
    std::vector<u32> parts;        // rows
    // Values of a field and whether they come from the content.
    std::vector<std::string> values(const Field& f, bool* from_data = nullptr) const;
};
struct Link {
    u32 from = 0, to = 0;         // rows
    const Field* field = nullptr; // null: "see also"
};
struct Problem {
    std::string entry; // "section/id" or empty
    std::string text;
    std::string fields; // titles of the empty ones, for people
};
struct Index {             // points into the Wiki and the Data it was built from
    std::vector<Row> rows; // by section, entries of the content first
    std::map<std::string, u32, std::less<>> by_key;
    std::vector<Link> links;
    std::vector<Problem> broken;                      // links to nothing
    std::vector<std::pair<std::string, u32>> aliases; // "section/pattern" of parts, and their whole
    const Row* find(std::string_view key) const;
    // Where a value of a link field goes: the entry of that id or the one that has it among its parts.
    const Row* follow(const Wiki& w, const Field& f, std::string_view value) const;
    const Row& whole(const Row& r) const { return r.whole < 0 ? r : rows[static_cast<usize>(r.whole)]; }
};
Index build_index(const Wiki& w, const Data& d);
// What is left to do or wrong: links to nothing, empty entries, "in game" that the content does not have.
std::vector<Problem> check(const Wiki& w, const Data& d, const Index& x);
// "adventure:grass[wet=true]" -> "grass": the id a value of the content refers to.
std::string_view value_id(std::string_view value);
// The entry a link of the content or of people goes to; in a section with variants den_1 is den.
std::string link_key(const Wiki& w, std::string_view section, std::string_view value);
std::string lower(std::string_view s); // Latin and Cyrillic (UTF-8), for the search

} // namespace vf::wiki
