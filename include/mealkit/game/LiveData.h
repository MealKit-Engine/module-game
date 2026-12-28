#pragma once

#include "mealkit/sim/Table.h"

// Edited tables in a running match (GameInstance::reloadData). State points at rows by index, so a live table can't just be replaced:
// a row keeps its index until the match ends, whatever its place in the file.
namespace mealkit::game {

// Rows are matched by id: known ids take the edited values, new ids are added at the end, and a row that was deleted (or renamed)
// stays as it was for what already uses it. RowRef fields that point at another table need data::resolveRows again afterwards.
// The next match reads the file as it is.
template <class Row>
void updateRows(sim::Table<Row>& live, const sim::Table<Row>& edited) {
    for (u32 i = 0; i < edited.size(); ++i) {
        const u32 at = live.find(edited.ids[i]);
        if (at != kNoRow) {
            live.rows[at] = edited.rows[i];
        } else {
            live.ids.push_back(edited.ids[i]);
            live.rows.push_back(edited.rows[i]);
        }
    }
}

} // namespace mealkit::game
