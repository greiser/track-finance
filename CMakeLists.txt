cmake_minimum_required(VERSION 3.25)

# Reuse a prebuilt vcpkg tree (main checkout's vcpkg_installed) from any worktree:
#   -DTF_VCPKG_INSTALLED=C:/dev/git/track-finance/vcpkg_installed   (or env TF_VCPKG_INSTALLED)
# tools/build.bat passes this automatically. Must be set before project().
if(NOT DEFINED TF_VCPKG_INSTALLED AND DEFINED ENV{TF_VCPKG_INSTALLED})
  set(TF_VCPKG_INSTALLED "$ENV{TF_VCPKG_INSTALLED}")
endif()
if(TF_VCPKG_INSTALLED)
  set(VCPKG_INSTALLED_DIR "${TF_VCPKG_INSTALLED}" CACHE PATH "" FORCE)
  set(VCPKG_MANIFEST_INSTALL OFF CACHE BOOL "" FORCE)
endif()
if(NOT DEFINED VCPKG_TARGET_TRIPLET)
  set(VCPKG_TARGET_TRIPLET x64-windows CACHE STRING "")
endif()
if(NOT CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{VCPKG_ROOT})
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "")
endif()

project(track_finance VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /MP /wd4100 /wd4996)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX UNICODE _UNICODE)
endif()

find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(Catch2 3 CONFIG REQUIRED)

# ---------------------------------------------------------------- core (no UI)
add_library(ledger_core STATIC
  src/core/Money.cpp
  src/core/Date.cpp
  src/core/Db.cpp
  src/core/BookSchema.cpp
  src/core/Ledger.cpp
  src/core/Budget.cpp
  src/core/Budgets.cpp
  src/core/QifImport.cpp
  src/core/ImportLimits.cpp
  src/core/OfxImport.cpp
  src/core/Reconcile.cpp
  src/core/Commands.cpp
  src/core/Fixture.cpp
  src/core/BalanceSheet.cpp
  src/core/Spending.cpp
  src/core/AccountOps.cpp
  src/core/CategoryOps.cpp
  src/core/TaxLines.cpp
  src/core/Invest.cpp
  src/core/Find.cpp
  src/core/CsvImport.cpp
  src/core/Schedule.cpp
  src/core/Reports.cpp
  src/core/Export.cpp
  src/core/PrintLayout.cpp
  src/core/Pdf.cpp
  src/core/QifExport.cpp
  src/core/Checks.cpp
  src/core/Sha256.cpp
  src/core/Attachments.cpp
  src/core/SafeWrite.cpp
  src/core/ImageDecode.cpp
  src/core/Json.cpp
  src/core/Quotes.cpp
  src/core/Journal.cpp
  src/core/InvImport.cpp
  src/core/Transfer.cpp
)
target_include_directories(ledger_core PUBLIC src/core)
target_link_libraries(ledger_core PUBLIC unofficial::sqlite3::sqlite3)

# ---------------------------------------------------------------- app
option(TF_BUILD_APP "Build the wxWidgets app" ON)
if(TF_BUILD_APP)
find_package(wxWidgets CONFIG REQUIRED)
# One file per view so parallel builders can own them independently.
set(TF_APP_SOURCES
  src/app/App.cpp
  src/app/Cli.cpp
  src/app/MainFrame.cpp
  src/app/NavSidebar.cpp
  src/app/Theme.cpp
  src/app/Screenshot.cpp
  src/app/Widgets.cpp
  src/app/Forms.cpp
  src/app/DateField.cpp
  src/app/AccountDialogs.cpp
  src/app/CategoryDialogs.cpp
  src/app/InvestDialogs.cpp
  src/app/views/AccountsView.cpp
  src/app/views/RegisterView.cpp
  src/app/views/RegisterEntry.cpp
  src/app/views/BudgetView.cpp
  src/app/BudgetDialogs.cpp
  src/app/views/CategoriesView.cpp
  src/app/views/HoldingsView.cpp
  src/app/views/ReportsView.cpp
  src/app/views/SpendingReport.cpp
  src/app/views/NetWorthReport.cpp
  src/app/views/ReportDraw.cpp
  src/app/views/ReportView.cpp
  src/app/views/ReportsHomeView.cpp
  src/app/views/ImportView.cpp
  src/app/views/CsvMapPanel.cpp
  src/app/views/ReconcileView.cpp
  src/app/views/FindView.cpp
  src/app/views/SchedulesView.cpp
  src/app/ScheduleDialogs.cpp
  src/app/ExportPrint.cpp
  src/app/Attach.cpp
  src/app/PdfRender.cpp
  src/app/Prefs.cpp
  src/app/views/AttachmentsView.cpp
  src/app/views/LotsView.cpp
  src/app/views/JournalView.cpp
  src/app/views/SplitEditor.cpp
  src/app/Http.cpp
  src/app/QuoteDialogs.cpp
  src/app/TransferDialogs.cpp
  src/app/Help.cpp
)
add_executable(track-finance WIN32 ${TF_APP_SOURCES} src/app/app.rc src/app/track-finance.manifest)
target_include_directories(track-finance PRIVATE src/app)
# The version (About, and the exe's file properties through app.rc) comes from project() above.
target_compile_definitions(track-finance PRIVATE
  TF_VERSION="${PROJECT_VERSION}" TF_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  TF_VERSION_MINOR=${PROJECT_VERSION_MINOR} TF_VERSION_PATCH=${PROJECT_VERSION_PATCH})
# winhttp: online price quotes (a Windows system DLL; nothing new ships next to the exe)
target_link_libraries(track-finance PRIVATE ledger_core wx::core wx::base winhttp)
set_target_properties(track-finance PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()

# ---------------------------------------------------------------- tests
enable_testing()
add_executable(ledger_tests
  tests/test_money_date.cpp
  tests/test_ledger.cpp
  tests/test_qif.cpp
  tests/test_ofx.cpp
  tests/test_reconcile.cpp
  tests/test_budget.cpp
  tests/test_budgets.cpp
  tests/test_commands.cpp
  tests/test_balance_sheet.cpp
  tests/test_spending.cpp
  tests/test_accounts.cpp
  tests/test_categories.cpp
  tests/test_invest.cpp
  tests/test_find.cpp
  tests/test_csv.cpp
  tests/test_csv_brokerage.cpp
  tests/test_schedule.cpp
  tests/test_reports.cpp
  tests/test_export.cpp
  tests/test_attachments.cpp
  tests/test_quotes.cpp
  tests/test_views.cpp
  tests/test_link_safety.cpp
  tests/test_book_safety.cpp
  tests/test_image_decode.cpp
  tests/test_safe_write.cpp
  tests/test_inv_import.cpp
  tests/test_import_security.cpp
  tests/test_import_limits.cpp
  tests/test_transfer.cpp
)
target_link_libraries(ledger_tests PRIVATE ledger_core Catch2::Catch2WithMain)
target_compile_definitions(ledger_tests PRIVATE TF_DATA_DIR="${CMAKE_SOURCE_DIR}/data" TF_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
set_target_properties(ledger_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
include(Catch)
catch_discover_tests(ledger_tests DISCOVERY_MODE PRE_TEST)
