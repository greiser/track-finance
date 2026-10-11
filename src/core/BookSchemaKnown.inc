// Generated (scratch script over every historical book): every sqlite_schema row (type, name,
// tbl_name, sql) a Track Finance book has ever held. Books made by each version that changed the
// schema (28525e3, f579908, 684dbfe, f6733cb, 8197e19, ed190ca, 2b9c41c, 88964bc, c902aad, 3c8a201,
// 049e280, e815e1f, 7271cf4, 2dbeff0, f55ed6d, d99d204, 49e2d0f and the current code), raw, after being
// opened (migrated) by the current code, and opened once more. Each ALTER TABLE ... ADD COLUMN the
// app ever ran was introduced once and never changed, and each table gains columns in one version
// only, so a book migrated through intermediate versions holds the same text as one migrated at
// once. Regenerate when the schema changes (see BookSchema.h); a test fails until then.
// {type, name, tbl_name, sql or nullptr (SQLite's automatic indexes)}
{"index", "att_txn", "attachments",
     "CREATE INDEX att_txn ON attachments(txn_id)"},
{"index", "inv_acct", "inv_txn",
     "CREATE INDEX inv_acct ON inv_txn(account_id)"},
{"index", "sp_acct", "splits",
     "CREATE INDEX sp_acct ON splits(account_id)"},
{"index", "sp_fitid", "splits",
     "CREATE INDEX sp_fitid ON splits(account_id, fitid) WHERE fitid <> ''"},
{"index", "sp_txn", "splits",
     "CREATE INDEX sp_txn ON splits(txn_id)"},
{"index", "sqlite_autoindex_attachment_blobs_1", "attachment_blobs",
     nullptr},
{"index", "sqlite_autoindex_budget_1", "budget",
     nullptr},
{"index", "sqlite_autoindex_budgets_1", "budgets",
     nullptr},
{"index", "sqlite_autoindex_csv_profiles_1", "csv_profiles",
     nullptr},
{"index", "sqlite_autoindex_meta_1", "meta",
     nullptr},
{"index", "sqlite_autoindex_payee_info_1", "payee_info",
     nullptr},
{"index", "sqlite_autoindex_payees_1", "payees",
     nullptr},
{"index", "sqlite_autoindex_prices_1", "prices",
     nullptr},
{"index", "sqlite_autoindex_saved_reports_1", "saved_reports",
     nullptr},
{"index", "sqlite_autoindex_saved_searches_1", "saved_searches",
     nullptr},
{"index", "sqlite_autoindex_schedule_occ_1", "schedule_occ",
     nullptr},
{"index", "sqlite_autoindex_schedule_splits_1", "schedule_splits",
     nullptr},
{"index", "sqlite_autoindex_securities_1", "securities",
     nullptr},
{"index", "sx_occ_txn", "schedule_occ",
     "CREATE INDEX sx_occ_txn ON schedule_occ(txn_id) WHERE txn_id <> 0"},
{"index", "tx_date", "transactions",
     "CREATE INDEX tx_date ON transactions(date)"},
{"table", "account_info", "account_info",
     "CREATE TABLE account_info(\n"
     "  account_id INTEGER PRIMARY KEY,\n"
     "  number TEXT NOT NULL DEFAULT '',\n"
     "  apr INTEGER,\n"
     "  apr_date INTEGER NOT NULL DEFAULT 0,\n"
     "  credit_limit INTEGER)"},
{"table", "accounts", "accounts",
     "CREATE TABLE accounts(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  parent_id INTEGER REFERENCES accounts(id),\n"
     "  name TEXT NOT NULL,\n"
     "  type INTEGER NOT NULL,\n"
     "  kind INTEGER NOT NULL DEFAULT 0,\n"
     "  description TEXT NOT NULL DEFAULT '',\n"
     "  ofx_acct_id TEXT NOT NULL DEFAULT '',\n"
     "  placeholder INTEGER NOT NULL DEFAULT 0,\n"
     "  hidden INTEGER NOT NULL DEFAULT 0,\n"
     "  on_budget INTEGER NOT NULL DEFAULT 1,\n"
     "  sort_order INTEGER NOT NULL DEFAULT 0)"},
{"table", "accounts", "accounts",
     "CREATE TABLE accounts(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  parent_id INTEGER REFERENCES accounts(id),\n"
     "  name TEXT NOT NULL,\n"
     "  type INTEGER NOT NULL,\n"
     "  kind INTEGER NOT NULL DEFAULT 0,\n"
     "  description TEXT NOT NULL DEFAULT '',\n"
     "  ofx_acct_id TEXT NOT NULL DEFAULT '',\n"
     "  placeholder INTEGER NOT NULL DEFAULT 0,\n"
     "  hidden INTEGER NOT NULL DEFAULT 0,\n"
     "  on_budget INTEGER NOT NULL DEFAULT 1,\n"
     "  sort_order INTEGER NOT NULL DEFAULT 0, security_id INTEGER NOT NULL DEFAULT 0)"},
{"table", "attachment_blobs", "attachment_blobs",
     "CREATE TABLE attachment_blobs(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  sha256 TEXT NOT NULL UNIQUE,\n"
     "  size INTEGER NOT NULL,\n"
     "  mime TEXT NOT NULL DEFAULT '',\n"
     "  data BLOB NOT NULL)"},
{"table", "attachments", "attachments",
     "CREATE TABLE attachments(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  txn_id INTEGER NOT NULL,\n"
     "  blob_id INTEGER NOT NULL DEFAULT 0,\n"
     "  name TEXT NOT NULL,\n"
     "  orig_name TEXT NOT NULL DEFAULT '',\n"
     "  kind INTEGER NOT NULL DEFAULT 0,\n"
     "  link TEXT NOT NULL DEFAULT '',\n"
     "  mime TEXT NOT NULL DEFAULT '',\n"
     "  size INTEGER NOT NULL DEFAULT 0,\n"
     "  sha256 TEXT NOT NULL DEFAULT '',\n"
     "  added INTEGER NOT NULL DEFAULT 0,\n"
     "  position INTEGER NOT NULL DEFAULT 0)"},
{"table", "budget", "budget",
     "CREATE TABLE \"budget\"(\n"
     "  budget_id INTEGER NOT NULL,\n"
     "  account_id INTEGER NOT NULL REFERENCES accounts(id),\n"
     "  month INTEGER NOT NULL,\n"
     "  assigned INTEGER NOT NULL,\n"
     "  PRIMARY KEY(budget_id, account_id, month))"},
{"table", "budget", "budget",
     "CREATE TABLE budget(\n"
     "  account_id INTEGER NOT NULL REFERENCES accounts(id),\n"
     "  month INTEGER NOT NULL,\n"
     "  assigned INTEGER NOT NULL,\n"
     "  PRIMARY KEY(account_id, month))"},
{"table", "budget", "budget",
     "CREATE TABLE budget(\n"
     "  budget_id INTEGER NOT NULL,\n"
     "  account_id INTEGER NOT NULL REFERENCES accounts(id),\n"
     "  month INTEGER NOT NULL,\n"
     "  assigned INTEGER NOT NULL,\n"
     "  PRIMARY KEY(budget_id, account_id, month))"},
{"table", "budget_category", "budget_category",
     "CREATE TABLE budget_category(\n"
     "  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),\n"
     "  carry_negative INTEGER NOT NULL DEFAULT 0)"},
{"table", "budgets", "budgets",
     "CREATE TABLE budgets(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  name TEXT NOT NULL UNIQUE COLLATE NOCASE,\n"
     "  start_month INTEGER NOT NULL,\n"
     "  months INTEGER NOT NULL DEFAULT 12,\n"
     "  notes TEXT NOT NULL DEFAULT '',\n"
     "  created INTEGER NOT NULL DEFAULT 0,\n"
     "  sort_order INTEGER NOT NULL DEFAULT 0)"},
{"table", "category_meta", "category_meta",
     "CREATE TABLE category_meta(\n"
     "  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),\n"
     "  tax_related INTEGER NOT NULL DEFAULT 0)"},
{"table", "category_meta", "category_meta",
     "CREATE TABLE category_meta(\n"
     "  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),\n"
     "  tax_related INTEGER NOT NULL DEFAULT 0,\n"
     "  tax_line TEXT NOT NULL DEFAULT '')"},
{"table", "category_meta", "category_meta",
     "CREATE TABLE category_meta(\n"
     "  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),\n"
     "  tax_related INTEGER NOT NULL DEFAULT 0, tax_line TEXT NOT NULL DEFAULT '')"},
{"table", "csv_profiles", "csv_profiles",
     "CREATE TABLE csv_profiles(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  name TEXT NOT NULL,\n"
     "  signature TEXT NOT NULL UNIQUE,\n"
     "  mapping TEXT NOT NULL,\n"
     "  account_id INTEGER NOT NULL DEFAULT 0,\n"
     "  last_used INTEGER NOT NULL DEFAULT 0,\n"
     "  use_count INTEGER NOT NULL DEFAULT 0)"},
{"table", "inv_txn", "inv_txn",
     "CREATE TABLE inv_txn(\n"
     "  txn_id INTEGER PRIMARY KEY REFERENCES transactions(id),\n"
     "  account_id INTEGER NOT NULL,\n"
     "  action INTEGER NOT NULL,\n"
     "  security_id INTEGER NOT NULL DEFAULT 0,\n"
     "  qty INTEGER NOT NULL DEFAULT 0,\n"
     "  price INTEGER NOT NULL DEFAULT 0,\n"
     "  commission INTEGER NOT NULL DEFAULT 0,\n"
     "  amount INTEGER NOT NULL DEFAULT 0,\n"
     "  other_account_id INTEGER NOT NULL DEFAULT 0,\n"
     "  split_num INTEGER NOT NULL DEFAULT 0,\n"
     "  split_den INTEGER NOT NULL DEFAULT 0,\n"
     "  lot_txn_id INTEGER NOT NULL DEFAULT 0)"},
{"table", "inv_txn", "inv_txn",
     "CREATE TABLE inv_txn(\n"
     "  txn_id INTEGER PRIMARY KEY REFERENCES transactions(id),\n"
     "  account_id INTEGER NOT NULL,\n"
     "  action INTEGER NOT NULL,\n"
     "  security_id INTEGER NOT NULL DEFAULT 0,\n"
     "  qty INTEGER NOT NULL DEFAULT 0,\n"
     "  price INTEGER NOT NULL DEFAULT 0,\n"
     "  commission INTEGER NOT NULL DEFAULT 0,\n"
     "  amount INTEGER NOT NULL DEFAULT 0,\n"
     "  other_account_id INTEGER NOT NULL DEFAULT 0,\n"
     "  split_num INTEGER NOT NULL DEFAULT 0,\n"
     "  split_den INTEGER NOT NULL DEFAULT 0,\n"
     "  lot_txn_id INTEGER NOT NULL DEFAULT 0, lot_method INTEGER NOT NULL DEFAULT 0, lot_picks TEXT NOT NULL DEFAULT '')"},
{"table", "meta", "meta",
     "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL)"},
{"table", "payee_info", "payee_info",
     "CREATE TABLE payee_info(name TEXT PRIMARY KEY COLLATE NOCASE, address TEXT NOT NULL DEFAULT '')"},
{"table", "payees", "payees",
     "CREATE TABLE payees(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE)"},
{"table", "prices", "prices",
     "CREATE TABLE prices(\n"
     "  security_id INTEGER NOT NULL REFERENCES securities(id),\n"
     "  date INTEGER NOT NULL,\n"
     "  price INTEGER NOT NULL,\n"
     "  PRIMARY KEY(security_id, date))"},
{"table", "prices", "prices",
     "CREATE TABLE prices(\n"
     "  security_id INTEGER NOT NULL REFERENCES securities(id),\n"
     "  date INTEGER NOT NULL,\n"
     "  price INTEGER NOT NULL, source TEXT NOT NULL DEFAULT '', fetched INTEGER NOT NULL DEFAULT 0,\n"
     "  PRIMARY KEY(security_id, date))"},
{"table", "quote_status", "quote_status",
     "CREATE TABLE quote_status(\n"
     "  security_id INTEGER PRIMARY KEY,\n"
     "  ok INTEGER NOT NULL DEFAULT 0,\n"
     "  error INTEGER NOT NULL DEFAULT 0,\n"
     "  message TEXT NOT NULL DEFAULT '',\n"
     "  source TEXT NOT NULL DEFAULT '',\n"
     "  date INTEGER NOT NULL DEFAULT 0,\n"
     "  price INTEGER NOT NULL DEFAULT 0,\n"
     "  prev_close INTEGER NOT NULL DEFAULT 0,\n"
     "  time_label TEXT NOT NULL DEFAULT '',\n"
     "  fetched INTEGER NOT NULL DEFAULT 0,\n"
     "  added INTEGER NOT NULL DEFAULT 0)"},
{"table", "reconciliations", "reconciliations",
     "CREATE TABLE reconciliations(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  account_id INTEGER NOT NULL REFERENCES accounts(id),\n"
     "  statement_date INTEGER NOT NULL,\n"
     "  statement_balance INTEGER NOT NULL,\n"
     "  finished_at TEXT NOT NULL)"},
{"table", "saved_reports", "saved_reports",
     "CREATE TABLE saved_reports(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  name TEXT NOT NULL UNIQUE COLLATE NOCASE,\n"
     "  kind TEXT NOT NULL,\n"
     "  spec TEXT NOT NULL,\n"
     "  sort_order INTEGER NOT NULL DEFAULT 0,\n"
     "  created INTEGER NOT NULL DEFAULT 0)"},
{"table", "saved_searches", "saved_searches",
     "CREATE TABLE saved_searches(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  name TEXT NOT NULL UNIQUE COLLATE NOCASE,\n"
     "  spec TEXT NOT NULL,\n"
     "  sort_order INTEGER NOT NULL DEFAULT 0)"},
{"table", "schedule_occ", "schedule_occ",
     "CREATE TABLE schedule_occ(\n"
     "  schedule_id INTEGER NOT NULL,\n"
     "  nominal INTEGER NOT NULL,\n"
     "  state INTEGER NOT NULL,\n"
     "  txn_id INTEGER NOT NULL DEFAULT 0,\n"
     "  new_date INTEGER NOT NULL DEFAULT 0,\n"
     "  auto INTEGER NOT NULL DEFAULT 0,\n"
     "  seen INTEGER NOT NULL DEFAULT 1,\n"
     "  handled_on INTEGER NOT NULL DEFAULT 0,\n"
     "  PRIMARY KEY(schedule_id, nominal))"},
{"table", "schedule_splits", "schedule_splits",
     "CREATE TABLE schedule_splits(\n"
     "  schedule_id INTEGER NOT NULL,\n"
     "  position INTEGER NOT NULL,\n"
     "  account_id INTEGER NOT NULL,\n"
     "  amount INTEGER NOT NULL,\n"
     "  memo TEXT NOT NULL DEFAULT '',\n"
     "  PRIMARY KEY(schedule_id, position))"},
{"table", "schedules", "schedules",
     "CREATE TABLE schedules(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  name TEXT NOT NULL,\n"
     "  payee TEXT NOT NULL DEFAULT '',\n"
     "  memo TEXT NOT NULL DEFAULT '',\n"
     "  account_id INTEGER NOT NULL,\n"
     "  estimated INTEGER NOT NULL DEFAULT 0,\n"
     "  freq INTEGER NOT NULL DEFAULT 4,\n"
     "  interval_n INTEGER NOT NULL DEFAULT 1,\n"
     "  day1 INTEGER NOT NULL DEFAULT 1,\n"
     "  day2 INTEGER NOT NULL DEFAULT 32,\n"
     "  weekday INTEGER NOT NULL DEFAULT 0,\n"
     "  nth INTEGER NOT NULL DEFAULT 1,\n"
     "  month INTEGER NOT NULL DEFAULT 1,\n"
     "  start_date INTEGER NOT NULL,\n"
     "  end_mode INTEGER NOT NULL DEFAULT 0,\n"
     "  end_date INTEGER NOT NULL DEFAULT 0,\n"
     "  end_count INTEGER NOT NULL DEFAULT 0,\n"
     "  adjust INTEGER NOT NULL DEFAULT 0,\n"
     "  mode INTEGER NOT NULL DEFAULT 0,\n"
     "  remind_days INTEGER NOT NULL DEFAULT 3,\n"
     "  paused INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_principal INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_apr INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_months INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_payment INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_liability INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_interest INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_escrow INTEGER NOT NULL DEFAULT 0,\n"
     "  loan_escrow_acct INTEGER NOT NULL DEFAULT 0)"},
{"table", "securities", "securities",
     "CREATE TABLE securities(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  symbol TEXT NOT NULL UNIQUE COLLATE NOCASE,\n"
     "  name TEXT NOT NULL DEFAULT '',\n"
     "  type INTEGER NOT NULL DEFAULT 0,\n"
     "  notes TEXT NOT NULL DEFAULT '')"},
{"table", "securities", "securities",
     "CREATE TABLE securities(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  symbol TEXT NOT NULL UNIQUE COLLATE NOCASE,\n"
     "  name TEXT NOT NULL DEFAULT '',\n"
     "  type INTEGER NOT NULL DEFAULT 0,\n"
     "  notes TEXT NOT NULL DEFAULT '', quote_on INTEGER NOT NULL DEFAULT 1, quote_symbol TEXT NOT NULL DEFAULT '', quote_source TEXT NOT NULL DEFAULT '')"},
{"table", "splits", "splits",
     "CREATE TABLE splits(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  txn_id INTEGER NOT NULL REFERENCES transactions(id) ON DELETE CASCADE,\n"
     "  account_id INTEGER NOT NULL REFERENCES accounts(id),\n"
     "  amount INTEGER NOT NULL,\n"
     "  memo TEXT NOT NULL DEFAULT '',\n"
     "  state TEXT NOT NULL DEFAULT 'n',\n"
     "  reconcile_date INTEGER NOT NULL DEFAULT 0,\n"
     "  fitid TEXT NOT NULL DEFAULT '',\n"
     "  position INTEGER NOT NULL DEFAULT 0)"},
{"table", "splits", "splits",
     "CREATE TABLE splits(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  txn_id INTEGER NOT NULL REFERENCES transactions(id) ON DELETE CASCADE,\n"
     "  account_id INTEGER NOT NULL REFERENCES accounts(id),\n"
     "  amount INTEGER NOT NULL,\n"
     "  memo TEXT NOT NULL DEFAULT '',\n"
     "  state TEXT NOT NULL DEFAULT 'n',\n"
     "  reconcile_date INTEGER NOT NULL DEFAULT 0,\n"
     "  fitid TEXT NOT NULL DEFAULT '',\n"
     "  position INTEGER NOT NULL DEFAULT 0, quantity INTEGER NOT NULL DEFAULT 0)"},
{"table", "transactions", "transactions",
     "CREATE TABLE transactions(\n"
     "  id INTEGER PRIMARY KEY,\n"
     "  date INTEGER NOT NULL,\n"
     "  num TEXT NOT NULL DEFAULT '',\n"
     "  payee_id INTEGER REFERENCES payees(id),\n"
     "  memo TEXT NOT NULL DEFAULT '')"},
