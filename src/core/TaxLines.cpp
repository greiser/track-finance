#include "TaxLines.h"

namespace tf {

namespace {

using S = TaxSide;

const std::vector<TaxLine> kLines = {
    // ---- W-2 (wages and withholding)
    {"W2:1", "Form W-2", "W-2", "Box 1", "Wages, tips, other compensation",
     "Taxable pay from an employer: salary, wages, bonuses, tips and commissions. Reported on Form 1040, line 1a.", S::Income},
    {"W2:2", "Form W-2", "W-2", "Box 2", "Federal income tax withheld",
     "Federal income tax your employer withheld from pay. Credited on Form 1040, line 25a.", S::Expense},
    {"W2:4", "Form W-2", "W-2", "Box 4", "Social security tax withheld",
     "Your share of social security (OASDI) tax withheld from pay. Not deductible; used to check excess withholding.", S::Expense},
    {"W2:6", "Form W-2", "W-2", "Box 6", "Medicare tax withheld",
     "Your share of Medicare tax withheld from pay. Not deductible; reported for reference.", S::Expense},
    {"W2:17", "Form W-2", "W-2", "Box 17", "State income tax withheld",
     "State income tax withheld from pay. Deductible on Schedule A, line 5a if you itemize.", S::Expense},
    // ---- Form 1040
    {"1040:3a", "Form 1040", "1040", "3a", "Qualified dividends",
     "Dividends that qualify for the lower capital gains rates (Form 1099-DIV, box 1b).", S::Income},
    {"1040:4b", "Form 1040", "1040", "4b", "IRA distributions, taxable",
     "Taxable part of withdrawals from traditional IRAs (Form 1099-R).", S::Income},
    {"1040:5b", "Form 1040", "1040", "5b", "Pensions and annuities, taxable",
     "Taxable part of pension and annuity payments (Form 1099-R).", S::Income},
    {"1040:6a", "Form 1040", "1040", "6a", "Social security benefits",
     "Total social security benefits received (Form SSA-1099, box 5).", S::Income},
    {"1040:26", "Form 1040", "1040", "26", "Estimated tax payments",
     "Federal estimated tax paid during the year (Form 1040-ES vouchers) and any overpayment applied from last year.", S::Expense},
    // ---- Schedule 1
    {"Sch1:1", "Schedule 1", "Sch 1", "1", "Taxable refunds of state and local income taxes",
     "State or local income tax refunds received this year, if you deducted those taxes last year (Form 1099-G).", S::Income},
    {"Sch1:7", "Schedule 1", "Sch 1", "7", "Unemployment compensation",
     "Unemployment benefits received (Form 1099-G, box 1).", S::Income},
    {"Sch1:8z", "Schedule 1", "Sch 1", "8z", "Other income",
     "Taxable income that has no line of its own, such as prizes, jury duty pay or hobby income.", S::Income},
    {"Sch1:13", "Schedule 1", "Sch 1", "13", "Health savings account deduction",
     "Your own contributions to an HSA (not through payroll). Figured on Form 8889.", S::Expense},
    {"Sch1:20", "Schedule 1", "Sch 1", "20", "IRA deduction",
     "Contributions to a traditional IRA that you can deduct.", S::Expense},
    {"Sch1:21", "Schedule 1", "Sch 1", "21", "Student loan interest deduction",
     "Interest paid on a qualified student loan (Form 1098-E), up to the yearly limit.", S::Expense},
    // ---- Schedule A (itemized deductions)
    {"SchA:1", "Schedule A", "Sch A", "1", "Medical and dental expenses",
     "Doctors, dentists, hospitals, prescriptions, glasses and health insurance you paid that were not reimbursed. "
     "Only the part above 7.5% of AGI is deductible.", S::Expense},
    {"SchA:5a", "Schedule A", "Sch A", "5a", "State and local income taxes",
     "State and local income taxes paid during the year, including estimated payments. Limited together with lines 5b and 5c.", S::Expense},
    {"SchA:5b", "Schedule A", "Sch A", "5b", "State and local real estate taxes",
     "Property taxes on real estate you own that is not used for business.", S::Expense},
    {"SchA:5c", "Schedule A", "Sch A", "5c", "State and local personal property taxes",
     "Yearly taxes based on the value of personal property, such as a car registration fee figured on value.", S::Expense},
    {"SchA:8a", "Schedule A", "Sch A", "8a", "Home mortgage interest (Form 1098)",
     "Mortgage interest and points reported to you on Form 1098 for your main or second home.", S::Expense},
    {"SchA:11", "Schedule A", "Sch A", "11", "Gifts to charity by cash or check",
     "Cash, check or card donations to qualified charities. Keep a receipt for each gift.", S::Expense},
    {"SchA:12", "Schedule A", "Sch A", "12", "Gifts to charity other than cash",
     "Donated goods (clothing, furniture, stock) at fair market value. Over $500 needs Form 8283.", S::Expense},
    // ---- Schedule B
    {"SchB:1", "Schedule B", "Sch B", "1", "Taxable interest",
     "Interest from banks, credit unions, bonds and seller-financed loans (Form 1099-INT).", S::Income},
    {"SchB:5", "Schedule B", "Sch B", "5", "Ordinary dividends",
     "Dividends from stocks and mutual funds (Form 1099-DIV, box 1a).", S::Income},
    // ---- Schedule C (sole proprietor / side business)
    {"SchC:1", "Schedule C", "Sch C", "1", "Gross receipts or sales",
     "Money received from customers for your business or side gig, including 1099-NEC and 1099-K income.", S::Income},
    {"SchC:6", "Schedule C", "Sch C", "6", "Other business income",
     "Business income that is not from sales, such as interest on business accounts or recovered bad debts.", S::Income},
    {"SchC:8", "Schedule C", "Sch C", "8", "Advertising",
     "Reasonable costs of advertising the business: online ads, print, radio, flyers, business cards and signs.", S::Expense},
    {"SchC:9", "Schedule C", "Sch C", "9", "Car and truck expenses",
     "Business use of a vehicle: standard mileage rate, or actual costs times the business-use share.", S::Expense},
    {"SchC:10", "Schedule C", "Sch C", "10", "Commissions and fees",
     "Commissions and platform or marketplace fees paid to run the business.", S::Expense},
    {"SchC:11", "Schedule C", "Sch C", "11", "Contract labor",
     "Payments to people who are not employees (file Form 1099-NEC for $600 or more).", S::Expense},
    {"SchC:15", "Schedule C", "Sch C", "15", "Insurance (other than health)",
     "Business insurance: liability, property, malpractice and similar policies.", S::Expense},
    {"SchC:17", "Schedule C", "Sch C", "17", "Legal and professional services",
     "Accountants, lawyers and other professionals hired for the business.", S::Expense},
    {"SchC:18", "Schedule C", "Sch C", "18", "Office expense",
     "Postage, printer ink, small office items and similar costs of running the office.", S::Expense},
    {"SchC:20b", "Schedule C", "Sch C", "20b", "Rent or lease: other business property",
     "Rent for an office, studio, storage space or business equipment.", S::Expense},
    {"SchC:21", "Schedule C", "Sch C", "21", "Repairs and maintenance",
     "Repairs that keep business property working, but do not add to its value or life.", S::Expense},
    {"SchC:22", "Schedule C", "Sch C", "22", "Supplies",
     "Materials and supplies used up in the business that are not inventory.", S::Expense},
    {"SchC:23", "Schedule C", "Sch C", "23", "Taxes and licenses",
     "Business licenses, permits, and state or local taxes on the business.", S::Expense},
    {"SchC:24a", "Schedule C", "Sch C", "24a", "Travel",
     "Business travel away from home: airfare, lodging and transport (not meals).", S::Expense},
    {"SchC:24b", "Schedule C", "Sch C", "24b", "Deductible meals",
     "Business meals while traveling or with clients; generally 50% deductible.", S::Expense},
    {"SchC:25", "Schedule C", "Sch C", "25", "Utilities",
     "Phone, internet and utilities for business property, or the business share of them.", S::Expense},
    {"SchC:27a", "Schedule C", "Sch C", "27a", "Other expenses",
     "Ordinary and necessary business costs with no line of their own, such as software, dues and education.", S::Expense},
    // ---- Schedule D
    {"SchD:13", "Schedule D", "Sch D", "13", "Capital gain distributions",
     "Capital gain distributions from mutual funds and REITs (Form 1099-DIV, box 2a).", S::Income},
    // ---- Schedule E (rental property)
    {"SchE:3", "Schedule E", "Sch E", "3", "Rents received",
     "Rent collected from tenants of a rental property.", S::Income},
    {"SchE:9", "Schedule E", "Sch E", "9", "Rental insurance",
     "Insurance premiums for a rental property.", S::Expense},
    {"SchE:12", "Schedule E", "Sch E", "12", "Rental mortgage interest",
     "Mortgage interest paid on a rental property (Form 1098).", S::Expense},
    {"SchE:14", "Schedule E", "Sch E", "14", "Rental repairs",
     "Repairs and maintenance on a rental property.", S::Expense},
    {"SchE:16", "Schedule E", "Sch E", "16", "Rental property taxes",
     "Real estate taxes on a rental property.", S::Expense},
    {"SchE:17", "Schedule E", "Sch E", "17", "Rental utilities",
     "Utilities you pay for a rental property.", S::Expense},
    // ---- credits
    {"F2441:2", "Form 2441", "2441", "2", "Child and dependent care expenses",
     "Day care, preschool and day camp costs so you could work; may give a credit.", S::Expense},
};

}  // namespace

const std::vector<TaxLine>& taxLines() { return kLines; }

std::vector<const TaxLine*> taxLinesFor(TaxSide side) {
    std::vector<const TaxLine*> out;
    for (auto& t : kLines)
        if (t.side == side) out.push_back(&t);
    return out;
}

const TaxLine* findTaxLine(std::string_view code) {
    if (code.empty()) return nullptr;
    for (auto& t : kLines)
        if (t.code == code) return &t;
    return nullptr;
}

int taxLineOrder(std::string_view code) {
    for (size_t i = 0; i < kLines.size(); ++i)
        if (kLines[i].code == code) return static_cast<int>(i);
    return 1 << 20;
}

std::string taxLineLabel(const TaxLine& t) {
    std::string s(t.form);
    s += t.line.rfind("Box", 0) == 0 ? ", " : ", line ";
    s += t.line;
    s += ": ";
    s += t.title;
    return s;
}

std::string taxLineShort(const TaxLine& t) {
    std::string s(t.formShort);
    s += ' ';
    s += t.line;
    s += " \xC2\xB7 ";
    s += t.title;
    return s;
}

}  // namespace tf
