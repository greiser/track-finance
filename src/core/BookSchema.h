// A book file is untrusted (books are shared, and attached to bug reports). Before the app reads
// or writes one, its schema must be one Track Finance itself produced: anything else in the file
// could run on the app's own writes (a trigger, a cascading or SET NULL foreign key, ON CONFLICT
// REPLACE / IGNORE, a CHECK / DEFAULT / generated-column / index expression, a collation) or
// change what a query returns (a view, a virtual table).
//
// The check does not interpret SQL. Every row of sqlite_schema (type, name, tbl_name, sql) must
// equal, byte for byte, a row some version of the app has produced (BookSchemaKnown.inc, collected
// from books made by every version that changed the schema, raw and migrated). SQLite's
// sqlite_stat1 / sqlite_stat4 tables (from ANALYZE; planner statistics, never code) are allowed
// with SQLite's own definition and dropped when the book is opened. Nothing else is: the app uses
// no AUTOINCREMENT, so not even sqlite_sequence.
//
// A book that fails is not opened. writeCleanCopy can then make a new book, with the app's own
// schema, holding only the plain column values of the app's tables read from the untrusted file
// (opened read-only, query_only, with the same protections); its schema, views, triggers,
// virtual tables, generated columns and unknown tables are never copied or evaluated.
//
// When the app's schema changes, the new rows must be added to BookSchemaKnown.inc (a test that
// opens a brand-new book fails until they are).
#pragma once
#include <string>

#include "Db.h"

namespace tf {

struct UntrustedBookError : DbError {
    using DbError::DbError;
};
// A book whose schema is the app's own but whose values no book made by the app can hold: an
// account numbered 0 or below (0 means "no account": the account would be its own child, and
// every walk of the tree would never end), or amounts, share quantities or prices beyond the
// ceilings entry and import enforce (Money::kMaxCents, kMaxImportQty, kMaxImportPrice), or whose
// totals could overflow. Such a book is not opened; a cleaned copy would hold the same values.
struct DamagedBookError : DbError {
    using DbError::DbError;
};

// "" when every object is one the app created; otherwise the first one that is not.
std::string bookSchemaProblem(Db& db);
// Throws UntrustedBookError naming it.
void checkBookSchema(Db& db);
// "" when every value is one the app can hold (see DamagedBookError); otherwise what is not.
std::string bookValuesProblem(Db& db);
// Throws DamagedBookError naming it.
void checkBookValues(Db& db);
// Drops SQLite's statistics tables (allowed by the check, never kept).
void dropBookStatistics(Db& db);

struct CleanCopyResult {
    int tables = 0;          // app tables copied
    int64_t rows = 0;
    std::string skipped;     // objects of the source that were not copied (for the message)
};
// Builds dst (which must not exist) from the plain values of src's app tables. Throws DbError.
CleanCopyResult writeCleanCopy(const std::string& src, const std::string& dst);

}  // namespace tf
