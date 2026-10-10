// A book file is untrusted (books are shared, and attached to bug reports). Before the app reads
// or writes one, its schema is checked against what Track Finance itself creates: anything else
// in the file could run on the app's own writes (a trigger, a cascading or SET NULL foreign key,
// a CHECK / DEFAULT / generated-column / index expression) or change what a query returns (a
// view). Such a book is refused, never opened and never rewritten.
//
// Allowed: the app's tables, each holding only the app's columns (every column an older version
// had still exists, so older books pass; their missing columns and tables are added on open) with
// the app's defaults; the app's indexes, with exactly the app's definition; SQLite's automatic
// indexes and its sqlite_sequence / sqlite_stat1 / sqlite_stat4 tables; foreign keys that are the
// app's own, or that take no action (they can only make a write fail, never change data).
// Refused: triggers, views, virtual tables, unknown tables or indexes, unknown or generated
// columns, CHECK constraints, defaults other than the app's, and foreign-key actions other than
// the app's (ON DELETE CASCADE on splits.txn_id).
#pragma once
#include <string>

#include "Db.h"

namespace tf {

struct UntrustedBookError : DbError {
    using DbError::DbError;
};

// Throws UntrustedBookError naming the first object Track Finance did not create.
void checkBookSchema(Db& db);
// "" when the schema is the app's; otherwise what is wrong (for tests and messages).
std::string bookSchemaProblem(Db& db);

}  // namespace tf
