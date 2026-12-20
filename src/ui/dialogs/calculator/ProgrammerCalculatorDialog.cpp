/**
 * @file ProgrammerCalculatorDialog.cpp
 * @brief Implementation of the floating Programmer's Calculator dialog for GridLock.
 *
 * Implements synchronized Hex/Dec/Oct/Bin base conversion, configurable 8/16/32/64-bit
 * word widths with signed/unsigned two's-complement support, BSWAP endianness toggling,
 * an interactive 64-bit clickable bit grid, IEEE-754 float/double and ASCII readouts,
 * and delegates expression evaluation and bit manipulation to CalculatorEngine.
 */

#include "ProgrammerCalculatorDialog.hpp"
#include "CalculatorEngine.hpp"

#include <algorithm>
#include <functional>

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

uint64_t ProgrammerCalculatorDialog::widthMask(int widthBits) {
    return calc_engine::widthMask(widthBits);
}

int64_t ProgrammerCalculatorDialog::signExtend(uint64_t val, int widthBits) {
    return calc_engine::signExtend(val, widthBits);
}

QString ProgrammerCalculatorDialog::formatGroupedBinary(uint64_t val, int widthBits) {
    return calc_engine::formatGroupedBinary(val, widthBits);
}

bool ProgrammerCalculatorDialog::evaluateExpression(const QString& expr, uint64_t currentValue,
                                                    int widthBits, bool isSigned,
                                                    uint64_t* outValue, QString* outError) {
    calc_engine::EvalResult res;
    if (!calc_engine::evaluate(expr, currentValue, widthBits, isSigned, 0.0, false, &res, outError)) {
        return false;
    }
    if (outValue) *outValue = res.intValue;
    return true;
}

ProgrammerCalculatorDialog::ProgrammerCalculatorDialog(QWidget* parent)
    : QDialog(parent, Qt::Window) {
    setObjectName(QStringLiteral("ProgrammerCalculatorDialog"));
    setWindowTitle(tr("Programmer's Calculator"));
    setModal(false);

    // Load user defaults from QSettings ("tools/calcDefaultWidth" and "tools/calcDefaultSigned").
    QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int savedWidth = settings.value(QStringLiteral("tools/calcDefaultWidth"), 64).toInt();
    m_wordWidth = (savedWidth == 8 || savedWidth == 16 || savedWidth == 32 || savedWidth == 64) ? savedWidth : 64;
    m_signedMode = settings.value(QStringLiteral("tools/calcDefaultSigned"), false).toBool();

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setObjectName(QStringLiteral("calcContentScrollArea"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    auto* contentHost = new QWidget(scrollArea);
    auto* contentLayout = new QVBoxLayout(contentHost);
    contentLayout->setContentsMargins(0, 0, 2, 0);
    contentLayout->setSpacing(8);
    scrollArea->setWidget(contentHost);
    root->addWidget(scrollArea, 1);

    // 1. Header bar with Word Width selector (64/32/16/8-bit), Signed toggle, and BSWAP.
    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(6);
    auto makeWidthBtn = [&](const QString& label, const QString& objName, int bits) {
        auto* btn = new QPushButton(label, contentHost);
        btn->setObjectName(objName);
        btn->setCheckable(true);
        btn->setAutoDefault(false);
        connect(btn, &QPushButton::clicked, this, [this, bits]() { setWordWidth(bits); });
        return btn;
    };
    m_width64Btn = makeWidthBtn(QStringLiteral("64-bit (QWORD)"), QStringLiteral("calcWidth64Btn"), 64);
    m_width32Btn = makeWidthBtn(QStringLiteral("32-bit (DWORD)"), QStringLiteral("calcWidth32Btn"), 32);
    m_width16Btn = makeWidthBtn(QStringLiteral("16-bit (WORD)"), QStringLiteral("calcWidth16Btn"), 16);
    m_width8Btn = makeWidthBtn(QStringLiteral("8-bit (BYTE)"), QStringLiteral("calcWidth8Btn"), 8);

    m_signedCheck = new QCheckBox(tr("Signed"), contentHost);
    m_signedCheck->setObjectName(QStringLiteral("calcSignedCheck"));
    m_signedCheck->setChecked(m_signedMode);
    connect(m_signedCheck, &QCheckBox::toggled, this, &ProgrammerCalculatorDialog::setSigned);

    m_bswapBtn = new QPushButton(tr("BSWAP"), contentHost);
    m_bswapBtn->setObjectName(QStringLiteral("calcBswapBtn"));
    m_bswapBtn->setToolTip(tr("Toggle little-endian / big-endian byte order for active width"));
    m_bswapBtn->setAutoDefault(false);
    connect(m_bswapBtn, &QPushButton::clicked, this, &ProgrammerCalculatorDialog::byteSwap);

    topBar->addWidget(m_width64Btn); topBar->addWidget(m_width32Btn);
    topBar->addWidget(m_width16Btn); topBar->addWidget(m_width8Btn);
    topBar->addSpacing(8); topBar->addWidget(m_signedCheck); topBar->addWidget(m_bswapBtn);
    topBar->addStretch(1);
    contentLayout->addLayout(topBar);

    // 2. Synchronized Base Editors card (HEX, DEC, OCT, BIN + 1-click Copy + IEEE-754/ASCII readouts).
    auto* basesGroup = new QGroupBox(tr("Synchronized Base Conversion"), contentHost);
    auto* basesGrid = new QGridLayout(basesGroup);
    basesGrid->setContentsMargins(10, 12, 10, 10);
    basesGrid->setSpacing(6);

    auto addBaseRow = [&](int row, const QString& label, const QString& editObj,
                          const QString& copyObj, int radix, QLineEdit** outEdit) {
        auto* lbl = new QLabel(label, basesGroup); lbl->setMinimumWidth((std::max)(48, lbl->sizeHint().width() + 8));
        auto* ed = new QLineEdit(basesGroup); ed->setObjectName(editObj);
        auto* copyBtn = new QPushButton(tr("Copy"), basesGroup);
        copyBtn->setObjectName(copyObj);
        copyBtn->setAutoDefault(false);
        copyBtn->setToolTip(tr("Copy %1 value to clipboard").arg(label));
        m_copyButtons.append(copyBtn);
        connect(copyBtn, &QPushButton::clicked, this, [ed, copyBtn]() {
            if (QClipboard* cb = QApplication::clipboard()) cb->setText(ed->text());
            const int seq = copyBtn->property("copyFlashSeq").toInt() + 1;
            copyBtn->setProperty("copyFlashSeq", seq);
            copyBtn->setText(QObject::tr("Copied!"));
            QPointer<QPushButton> btnGuard(copyBtn);
            QTimer::singleShot(1200, copyBtn, [btnGuard, seq]() {
                if (btnGuard && btnGuard->property("copyFlashSeq").toInt() == seq) {
                    btnGuard->setText(QObject::tr("Copy"));
                }
            });
        });
        connect(ed, &QLineEdit::textChanged, this, [this, ed, radix, label](const QString& raw) {
            if (m_updatingViews) return;
            uint64_t parsed = 0ULL;
            if (calc_engine::parseBaseInput(raw, radix, m_wordWidth, m_signedMode, &parsed)) {
                setBaseInputInvalid(ed, false);
                if (m_exprStatusLabel && m_exprStatusLabel->text().startsWith(QStringLiteral("Invalid "))) {
                    m_exprStatusLabel->clear();
                }
                m_hasFloatValue = false;
                m_value = parsed;
                syncAllViews(ed);
            } else {
                setBaseInputInvalid(ed, true,
                                    tr("Invalid %1 input for %2-bit %3 value")
                                        .arg(label)
                                        .arg(m_wordWidth)
                                        .arg(m_signedMode ? tr("signed") : tr("unsigned")));
                if (m_exprStatusLabel) {
                    m_exprStatusLabel->setText(tr("Invalid %1 input").arg(label));
                }
            }
        });
        basesGrid->addWidget(lbl, row, 0); basesGrid->addWidget(ed, row, 1); basesGrid->addWidget(copyBtn, row, 2);
        *outEdit = ed;
    };
    addBaseRow(0, QStringLiteral("HEX"), QStringLiteral("calcHexEdit"), QStringLiteral("calcHexCopyBtn"), 16, &m_hexEdit);
    addBaseRow(1, QStringLiteral("DEC"), QStringLiteral("calcDecEdit"), QStringLiteral("calcDecCopyBtn"), 10, &m_decEdit);
    addBaseRow(2, QStringLiteral("OCT"), QStringLiteral("calcOctEdit"), QStringLiteral("calcOctCopyBtn"), 8, &m_octEdit);
    addBaseRow(3, QStringLiteral("BIN"), QStringLiteral("calcBinEdit"), QStringLiteral("calcBinCopyBtn"), 2, &m_binEdit);

    m_floatReadoutLabel = new QLabel(basesGroup); m_floatReadoutLabel->setObjectName(QStringLiteral("calcFloatLabel"));
    m_asciiReadoutLabel = new QLabel(basesGroup); m_asciiReadoutLabel->setObjectName(QStringLiteral("calcAsciiLabel"));
    auto* metaRow = new QHBoxLayout();
    metaRow->addWidget(m_floatReadoutLabel, 1); metaRow->addWidget(m_asciiReadoutLabel);
    basesGrid->addLayout(metaRow, 4, 0, 1, 3);
    contentLayout->addWidget(basesGroup);

    // 3. Interactive 64-Bit Clickable Bit-Toggle Grid (63..32 on top, 31..0 on bottom, nibble-grouped).
    auto* bitGroup = new QGroupBox(tr("Interactive 64-Bit Toggle Grid"), contentHost);
    auto* bitLayout = new QVBoxLayout(bitGroup);
    bitLayout->setContentsMargins(8, 10, 8, 8); bitLayout->setSpacing(6);

    auto addBitRow = [&](int highBit, int lowBit) {
        auto* rowLayout = new QHBoxLayout(); rowLayout->setSpacing(6);
        for (int nibbleHigh = highBit; nibbleHigh >= lowBit; nibbleHigh -= 4) {
            auto* nibbleCol = new QVBoxLayout(); nibbleCol->setSpacing(2);
            auto* idxLbl = new QLabel(QString::number(nibbleHigh), bitGroup);
            idxLbl->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            idxLbl->setObjectName(QStringLiteral("calcBitIndexLabel"));
            nibbleCol->addWidget(idxLbl);

            auto* nibbleBtns = new QHBoxLayout(); nibbleBtns->setSpacing(2);
            for (int b = nibbleHigh; b >= nibbleHigh - 3; --b) {
                auto* btn = new QPushButton(QStringLiteral("0"), bitGroup);
                btn->setObjectName(QStringLiteral("calcBitBtn_%1").arg(b));
                btn->setAutoDefault(false);
                btn->setToolTip(tr("Bit %1 (0x%2)").arg(b).arg(1ULL << b, 0, 16));
                btn->setAccessibleName(tr("Toggle Bit %1").arg(b));
                connect(btn, &QPushButton::clicked, this, [this, b]() { toggleBit(b); });
                m_bitButtons[static_cast<size_t>(b)] = btn;
                nibbleBtns->addWidget(btn);
            }
            nibbleCol->addLayout(nibbleBtns);
            rowLayout->addLayout(nibbleCol);
        }
        bitLayout->addLayout(rowLayout);
    };
    addBitRow(63, 32); addBitRow(31, 0);
    contentLayout->addWidget(bitGroup);

    // 4. Bitwise & Arithmetic Expression Evaluator + Full Programmer's Calculator Keypad.
    auto* exprGroup = new QGroupBox(tr("Bitwise && Arithmetic Expression Evaluator"), contentHost);
    auto* exprVBox = new QVBoxLayout(exprGroup);
    exprVBox->setContentsMargins(10, 12, 10, 10); exprVBox->setSpacing(8);

    auto* exprRow = new QHBoxLayout(); exprRow->setSpacing(6);
    m_exprEdit = new QLineEdit(exprGroup);
    m_exprEdit->setObjectName(QStringLiteral("calcExprEdit"));
    m_exprEdit->setPlaceholderText(tr("e.g., 3.3 * 2, (0x10 << 4) | 0x05, 0b1010 ^ 0xff, $ + 64"));
    connect(m_exprEdit, &QLineEdit::returnPressed, this, [this]() { evaluateAndApplyExpression(m_exprEdit->text()); });
    exprRow->addWidget(m_exprEdit, 1);

    auto* radixLbl = new QLabel(tr("RADIX:"), exprGroup);
    radixLbl->setObjectName(QStringLiteral("calcBitIndexLabel"));
    exprRow->addWidget(radixLbl);

    auto makeRadixBtn = [&](const QString& label, const QString& objName, int radix) {
        auto* btn = new QPushButton(label, exprGroup);
        btn->setObjectName(objName); btn->setCheckable(true); btn->setAutoDefault(false);
        connect(btn, &QPushButton::clicked, this, [this, radix]() { setInputRadix(radix); });
        exprRow->addWidget(btn); return btn;
    };
    m_radixDecBtn = makeRadixBtn(QStringLiteral("DEC"), QStringLiteral("calcRadixDecBtn"), 10);
    m_radixHexBtn = makeRadixBtn(QStringLiteral("HEX"), QStringLiteral("calcRadixHexBtn"), 16);
    m_radixOctBtn = makeRadixBtn(QStringLiteral("OCT"), QStringLiteral("calcRadixOctBtn"), 8);
    m_radixBinBtn = makeRadixBtn(QStringLiteral("BIN"), QStringLiteral("calcRadixBinBtn"), 2);

    m_ansBtn = new QPushButton(tr("ANS"), exprGroup);
    m_ansBtn->setObjectName(QStringLiteral("calcAnsBtn"));
    m_ansBtn->setToolTip(tr("Insert current register value into expression"));
    m_ansBtn->setAutoDefault(false);
    connect(m_ansBtn, &QPushButton::clicked, this, &ProgrammerCalculatorDialog::insertCurrentValueToken);
    exprRow->addWidget(m_ansBtn);
    exprVBox->addLayout(exprRow);

    auto* padGrid = new QGridLayout();
    padGrid->setHorizontalSpacing(6); padGrid->setVerticalSpacing(6);
    for (int c = 0; c < 8; ++c) padGrid->setColumnStretch(c, 1);

    auto makePadBtn = [&](const QString& text, const QString& objName, const QString& role,
                          int r, int c, int cs, std::function<void()> cb) {
        auto* btn = new QPushButton(text, exprGroup);
        btn->setObjectName(objName); btn->setProperty("calcRole", role);
        btn->setAutoDefault(false);
        btn->setDefault(false);
        connect(btn, &QPushButton::clicked, this, std::move(cb));
        padGrid->addWidget(btn, r, c, 1, cs);
        m_padButtons.append(btn);
        return btn;
    };
    auto makeDigitBtn = [&](int digitVal, const QString& label, int r, int c) {
        const char16_t ch = label.at(0).unicode();
        m_digitButtons[static_cast<size_t>(digitVal)] = makePadBtn(
            label, QStringLiteral("calcKey_%1").arg(label),
            digitVal >= 10 ? QStringLiteral("hex") : QStringLiteral("digit"),
            r, c, 1, [this, ch]() { pressDigitKey(ch); });
    };

    // Row 0: A, B, 7, 8, 9, AND, OR, AC
    makeDigitBtn(10, QStringLiteral("A"), 0, 0); makeDigitBtn(11, QStringLiteral("B"), 0, 1);
    makeDigitBtn(7, QStringLiteral("7"), 0, 2); makeDigitBtn(8, QStringLiteral("8"), 0, 3); makeDigitBtn(9, QStringLiteral("9"), 0, 4);
    makePadBtn(QStringLiteral("AND"), QStringLiteral("calcOpAndBtn"), QStringLiteral("op"), 0, 5, 1, [this]() { insertOperatorToken(QStringLiteral(" & ")); });
    makePadBtn(QStringLiteral("OR"), QStringLiteral("calcOpOrBtn"), QStringLiteral("op"), 0, 6, 1, [this]() { insertOperatorToken(QStringLiteral(" | ")); });
    makePadBtn(QStringLiteral("AC"), QStringLiteral("calcOpClearBtn"), QStringLiteral("clear"), 0, 7, 1, [this]() { clearAll(); });

    // Row 1: C, D, 4, 5, 6, XOR, NOT, Backspace
    makeDigitBtn(12, QStringLiteral("C"), 1, 0); makeDigitBtn(13, QStringLiteral("D"), 1, 1);
    makeDigitBtn(4, QStringLiteral("4"), 1, 2); makeDigitBtn(5, QStringLiteral("5"), 1, 3); makeDigitBtn(6, QStringLiteral("6"), 1, 4);
    makePadBtn(QStringLiteral("XOR"), QStringLiteral("calcOpXorBtn"), QStringLiteral("op"), 1, 5, 1, [this]() { insertOperatorToken(QStringLiteral(" ^ ")); });
    makePadBtn(QStringLiteral("NOT"), QStringLiteral("calcOpNotBtn"), QStringLiteral("op"), 1, 6, 1, [this]() {
        if (m_exprEdit && m_exprEdit->text().trimmed().isEmpty()) setValue(~m_value);
        else if (m_exprEdit) { m_exprEdit->insert(QStringLiteral("~")); m_exprEdit->setFocus(); }
    });
    makePadBtn(QStringLiteral("⌫"), QStringLiteral("calcKeyBackspace"), QStringLiteral("clear"), 1, 7, 1, [this]() { backspaceExpression(); })->setAccessibleName(tr("Backspace"));

    // Row 2: E, F, 1, 2, 3, <<, >>, (
    makeDigitBtn(14, QStringLiteral("E"), 2, 0); makeDigitBtn(15, QStringLiteral("F"), 2, 1);
    makeDigitBtn(1, QStringLiteral("1"), 2, 2); makeDigitBtn(2, QStringLiteral("2"), 2, 3); makeDigitBtn(3, QStringLiteral("3"), 2, 4);
    makePadBtn(QStringLiteral("<<"), QStringLiteral("calcOpShlBtn"), QStringLiteral("op"), 2, 5, 1, [this]() { insertOperatorToken(QStringLiteral(" << ")); });
    makePadBtn(QStringLiteral(">>"), QStringLiteral("calcOpShrBtn"), QStringLiteral("op"), 2, 6, 1, [this]() { insertOperatorToken(QStringLiteral(" >> ")); });
    makePadBtn(QStringLiteral("("), QStringLiteral("calcKeyLParen"), QStringLiteral("op"), 2, 7, 1, [this]() {
        if (!m_exprEdit) return;
        if (m_justEvaluated) { m_exprEdit->clear(); m_justEvaluated = false; }
        m_exprEdit->insert(QStringLiteral("(")); m_exprEdit->setFocus();
    });

    // Row 3: ROL, ROR, ±, 0, ., ÷, ×, )
    makePadBtn(QStringLiteral("ROL"), QStringLiteral("calcOpRolBtn"), QStringLiteral("op"), 3, 0, 1, [this]() { rotateLeft(1); });
    makePadBtn(QStringLiteral("ROR"), QStringLiteral("calcOpRorBtn"), QStringLiteral("op"), 3, 1, 1, [this]() { rotateRight(1); });
    makePadBtn(QStringLiteral("±"), QStringLiteral("calcKeyNegate"), QStringLiteral("op"), 3, 2, 1, [this]() { toggleNegateExpression(); })->setAccessibleName(tr("Negate"));
    makeDigitBtn(0, QStringLiteral("0"), 3, 3);
    m_dotBtn = makePadBtn(QStringLiteral("."), QStringLiteral("calcKeyDot"), QStringLiteral("digit"), 3, 4, 1, [this]() { pressDotKey(); });
    if (m_dotBtn) m_dotBtn->setAccessibleName(tr("Decimal Point"));
    makePadBtn(QStringLiteral("÷"), QStringLiteral("calcOpDivBtn"), QStringLiteral("op"), 3, 5, 1, [this]() { insertOperatorToken(QStringLiteral(" / ")); })->setAccessibleName(tr("Divide"));
    makePadBtn(QStringLiteral("×"), QStringLiteral("calcOpMulBtn"), QStringLiteral("op"), 3, 6, 1, [this]() { insertOperatorToken(QStringLiteral(" * ")); })->setAccessibleName(tr("Multiply"));
    makePadBtn(QStringLiteral(")"), QStringLiteral("calcKeyRParen"), QStringLiteral("op"), 3, 7, 1, [this]() {
        if (m_exprEdit) { m_exprEdit->insert(QStringLiteral(")")); m_exprEdit->setFocus(); }
    });

    // Row 4: status label (cols 0..2), %, -, +, and wide highlighted = (cols 6..7)
    m_exprStatusLabel = new QLabel(exprGroup);
    m_exprStatusLabel->setObjectName(QStringLiteral("calcExprStatusLabel"));
    padGrid->addWidget(m_exprStatusLabel, 4, 0, 1, 3);
    makePadBtn(QStringLiteral("%"), QStringLiteral("calcOpModBtn"), QStringLiteral("op"), 4, 3, 1, [this]() { insertOperatorToken(QStringLiteral(" % ")); });
    makePadBtn(QStringLiteral("-"), QStringLiteral("calcOpSubBtn"), QStringLiteral("op"), 4, 4, 1, [this]() { insertOperatorToken(QStringLiteral(" - ")); });
    makePadBtn(QStringLiteral("+"), QStringLiteral("calcOpAddBtn"), QStringLiteral("op"), 4, 5, 1, [this]() { insertOperatorToken(QStringLiteral(" + ")); });
    m_evalBtn = makePadBtn(QStringLiteral("="), QStringLiteral("calcExprEvalBtn"), QStringLiteral("eval"), 4, 6, 2, [this]() { evaluateAndApplyExpression(m_exprEdit->text()); });
    if (m_evalBtn) {
        m_evalBtn->setAccessibleName(tr("Evaluate Expression"));
        m_evalBtn->setAutoDefault(true);
        m_evalBtn->setDefault(true);
    }

    exprVBox->addLayout(padGrid);
    contentLayout->addWidget(exprGroup);
    contentLayout->addStretch(1);

    auto* footerBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    footerBox->setObjectName(QStringLiteral("calcFooterBox"));
    m_closeBtn = footerBox->button(QDialogButtonBox::Close);
    if (m_closeBtn) {
        m_closeBtn->setObjectName(QStringLiteral("calcCloseBtn"));
        m_closeBtn->setAutoDefault(false);
        m_closeBtn->setDefault(false);
    }
    connect(footerBox, &QDialogButtonBox::rejected, this, &QDialog::close);
    root->addWidget(footerBox);

    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });

    clampToAvailableGeometry();
    syncKeypadRadixState();
    reloadStyle();
    syncAllViews();
}

void ProgrammerCalculatorDialog::setValue(uint64_t val) {
    m_hasFloatValue = false; m_value = val & widthMask(m_wordWidth); syncAllViews();
}

void ProgrammerCalculatorDialog::setWordWidth(int bits) {
    if (bits != 8 && bits != 16 && bits != 32 && bits != 64) return;
    m_wordWidth = bits; m_value &= widthMask(m_wordWidth); syncAllViews();
}

void ProgrammerCalculatorDialog::setSigned(bool enabled) {
    m_signedMode = enabled;
    if (m_signedCheck && m_signedCheck->isChecked() != enabled) {
        m_signedCheck->blockSignals(true); m_signedCheck->setChecked(enabled); m_signedCheck->blockSignals(false);
    }
    syncAllViews();
}

void ProgrammerCalculatorDialog::byteSwap() {
    m_hasFloatValue = false;
    m_value = calc_engine::byteSwap(m_value, m_wordWidth);
    syncAllViews();
}

void ProgrammerCalculatorDialog::rotateLeft(int count) {
    m_hasFloatValue = false;
    m_value = calc_engine::rotateLeft(m_value, m_wordWidth, count);
    syncAllViews();
}

void ProgrammerCalculatorDialog::rotateRight(int count) {
    m_hasFloatValue = false;
    m_value = calc_engine::rotateRight(m_value, m_wordWidth, count);
    syncAllViews();
}

void ProgrammerCalculatorDialog::toggleBit(int bitIndex) {
    if (bitIndex < 0 || bitIndex >= m_wordWidth) return;
    m_hasFloatValue = false;
    m_value = (m_value ^ (1ULL << bitIndex)) & widthMask(m_wordWidth);
    syncAllViews();
}

bool ProgrammerCalculatorDialog::evaluateAndApplyExpression(const QString& expr) {
    calc_engine::EvalResult res;
    QString err;
    if (!calc_engine::evaluate(expr, m_value, m_wordWidth, m_signedMode, m_floatValue, m_hasFloatValue, &res, &err)) {
        if (m_exprStatusLabel) m_exprStatusLabel->setText(QStringLiteral("Error: %1").arg(err));
        return false;
    }
    m_value = res.intValue;
    m_floatValue = res.floatValue;
    m_hasFloatValue = res.isFloat;
    m_justEvaluated = true;
    if (res.isFloat && res.floatValue < 0.0 && !m_signedMode) setSigned(true);
    if (m_exprStatusLabel) {
        const QString decStr = m_signedMode ? QString::number(signExtend(m_value, m_wordWidth)) : QString::number(m_value);
        const QString hexStr = QString::number(m_value, 16).toUpper();
        m_exprStatusLabel->setText(res.isFloat
                                       ? QStringLiteral("Result = %1 (int: %2, 0x%3)").arg(QString::number(res.floatValue, 'g', 12), decStr, hexStr)
                                       : QStringLiteral("Result = 0x%1 (%2)").arg(hexStr, decStr));
    }
    syncAllViews();
    return true;
}

void ProgrammerCalculatorDialog::setInitialTextOrValue(const QString& text) {
    const QString s = calc_engine::normalizeInitialInput(text);
    if (s.isEmpty()) return;
    if (s.startsWith(QLatin1Char('-')) && !s.mid(1).trimmed().contains(QLatin1Char(' '))) setSigned(true);
    calc_engine::EvalResult res;
    QString err;
    if (calc_engine::evaluate(s, m_value, m_wordWidth, m_signedMode, m_floatValue, m_hasFloatValue, &res, &err)) {
        m_value = res.intValue;
        m_floatValue = res.floatValue;
        m_hasFloatValue = res.isFloat;
        m_justEvaluated = true;
        if (res.isFloat && res.floatValue < 0.0 && !m_signedMode) setSigned(true);
        if (m_exprStatusLabel) m_exprStatusLabel->clear();
        if (m_exprEdit) m_exprEdit->setText(calc_engine::formatInitialExpressionText(s, m_value, res.isFloat));
        syncAllViews();
        return;
    }
    if (m_exprEdit) m_exprEdit->setText(s);
    evaluateAndApplyExpression(s);
}

QPushButton* ProgrammerCalculatorDialog::bitButton(int bitIndex) const {
    return (bitIndex >= 0 && bitIndex < 64) ? m_bitButtons[static_cast<size_t>(bitIndex)] : nullptr;
}

QPushButton* ProgrammerCalculatorDialog::keypadDigitButton(int digitVal) const {
    return (digitVal >= 0 && digitVal < 16) ? m_digitButtons[static_cast<size_t>(digitVal)] : nullptr;
}

void ProgrammerCalculatorDialog::setInputRadix(int radix) {
    if (radix != 2 && radix != 8 && radix != 10 && radix != 16) return;
    m_inputRadix = radix; syncKeypadRadixState();
}

void ProgrammerCalculatorDialog::syncKeypadRadixState() {
    if (m_radixDecBtn) m_radixDecBtn->setChecked(m_inputRadix == 10);
    if (m_radixHexBtn) m_radixHexBtn->setChecked(m_inputRadix == 16);
    if (m_radixOctBtn) m_radixOctBtn->setChecked(m_inputRadix == 8);
    if (m_radixBinBtn) m_radixBinBtn->setChecked(m_inputRadix == 2);
    if (m_dotBtn) m_dotBtn->setEnabled(m_inputRadix == 10);
    for (int d = 0; d < 16; ++d) {
        if (QPushButton* btn = m_digitButtons[static_cast<size_t>(d)]) btn->setEnabled(d < m_inputRadix);
    }
}

QString ProgrammerCalculatorDialog::formatValueForRadix(uint64_t val, int radix) const {
    return calc_engine::formatValueForRadix(val, m_wordWidth, radix, m_signedMode, m_floatValue, m_hasFloatValue);
}

void ProgrammerCalculatorDialog::pressDigitKey(char16_t digitChar) {
    if (!m_exprEdit) return;
    if (m_justEvaluated) { m_exprEdit->clear(); m_justEvaluated = false; }
    QString next;
    if (!calc_engine::appendDigitToExpression(m_exprEdit->text(), digitChar, m_inputRadix, &next)) return;
    m_exprEdit->setText(next);
    m_exprEdit->setFocus();
}

void ProgrammerCalculatorDialog::pressDotKey() {
    if (!m_exprEdit || m_inputRadix != 10) return;
    if (m_justEvaluated) { m_exprEdit->clear(); m_justEvaluated = false; }
    QString next;
    if (!calc_engine::appendDotToExpression(m_exprEdit->text(), &next)) return;
    m_exprEdit->setText(next);
    m_exprEdit->setFocus();
}

void ProgrammerCalculatorDialog::insertCurrentValueToken() {
    if (!m_exprEdit) return;
    if (m_justEvaluated) { m_exprEdit->clear(); m_justEvaluated = false; }
    m_exprEdit->insert(formatValueForRadix(m_value, m_inputRadix));
    m_exprEdit->setFocus();
}

void ProgrammerCalculatorDialog::backspaceExpression() {
    if (!m_exprEdit) return;
    m_justEvaluated = false;
    if (m_exprEdit->text().isEmpty()) return;
    m_exprEdit->setText(calc_engine::backspaceExpressionText(m_exprEdit->text()));
    m_exprEdit->setFocus();
}

void ProgrammerCalculatorDialog::clearAll() {
    m_justEvaluated = false; m_hasFloatValue = false; m_floatValue = 0.0;
    if (m_exprEdit) m_exprEdit->clear();
    if (m_exprStatusLabel) m_exprStatusLabel->clear();
    setValue(0ULL);
}

void ProgrammerCalculatorDialog::toggleNegateExpression() {
    if (!m_exprEdit) return;
    const QString cur = m_exprEdit->text().trimmed();
    if (cur.isEmpty() || m_justEvaluated) {
        m_justEvaluated = false;
        if (m_hasFloatValue) {
            m_floatValue = -m_floatValue;
            m_value = calc_engine::doubleToMaskedUint64(m_floatValue, m_wordWidth, m_signedMode);
            if (m_floatValue < 0.0 && !m_signedMode) setSigned(true); else syncAllViews();
        } else {
            setValue(0ULL - m_value);
        }
        m_exprEdit->setText(formatValueForRadix(m_value, m_inputRadix));
    } else if (cur.startsWith(QStringLiteral("-(")) && cur.endsWith(QLatin1Char(')'))) {
        m_exprEdit->setText(cur.mid(2, cur.size() - 3));
    } else {
        m_exprEdit->setText(QStringLiteral("-(%1)").arg(cur));
    }
    m_exprEdit->setFocus();
}

void ProgrammerCalculatorDialog::insertOperatorToken(const QString& opToken) {
    if (!m_exprEdit) return;
    const QString trimmed = m_exprEdit->text().trimmed();
    if (trimmed.isEmpty() || m_justEvaluated) {
        m_justEvaluated = false;
        m_exprEdit->setText(formatValueForRadix(m_value, m_inputRadix) + opToken);
    } else {
        m_exprEdit->setText(m_exprEdit->text() + opToken);
    }
    m_exprEdit->setFocus();
}

void ProgrammerCalculatorDialog::setBaseInputInvalid(QLineEdit* ed, bool invalid, const QString& errTip) {
    if (!ed) return;
    const bool wasInvalid = ed->property("invalidInput").toBool();
    ed->setToolTip(invalid ? errTip : QString());
    if (wasInvalid == invalid) return;
    ed->setProperty("invalidInput", invalid);
    ed->style()->unpolish(ed);
    ed->style()->polish(ed);
    ed->update();
}

void ProgrammerCalculatorDialog::syncAllViews(QLineEdit* skipEditor) {
    m_updatingViews = true;
    if (m_width64Btn) m_width64Btn->setChecked(m_wordWidth == 64);
    if (m_width32Btn) m_width32Btn->setChecked(m_wordWidth == 32);
    if (m_width16Btn) m_width16Btn->setChecked(m_wordWidth == 16);
    if (m_width8Btn) m_width8Btn->setChecked(m_wordWidth == 8);

    const uint64_t masked = m_value & widthMask(m_wordWidth);
    if (m_hexEdit && skipEditor != m_hexEdit) {
        m_hexEdit->setText(QStringLiteral("0x%1").arg(QString::number(masked, 16).toUpper()));
        setBaseInputInvalid(m_hexEdit, false);
    }
    if (m_decEdit && skipEditor != m_decEdit) {
        m_decEdit->setText(m_signedMode ? QString::number(signExtend(masked, m_wordWidth)) : QString::number(masked));
        setBaseInputInvalid(m_decEdit, false);
    }
    if (m_octEdit && skipEditor != m_octEdit) {
        m_octEdit->setText(QString::number(masked, 8));
        setBaseInputInvalid(m_octEdit, false);
    }
    if (m_binEdit && skipEditor != m_binEdit) {
        m_binEdit->setText(formatGroupedBinary(masked, m_wordWidth));
        setBaseInputInvalid(m_binEdit, false);
    }

    for (int b = 0; b < 64; ++b) {
        QPushButton* btn = m_bitButtons[static_cast<size_t>(b)];
        if (!btn) continue;
        const bool inRange = (b < m_wordWidth), bitSet = inRange && (((masked >> b) & 1ULL) != 0ULL);
        btn->setEnabled(inRange); btn->setText(bitSet ? QStringLiteral("1") : QStringLiteral("0"));
        btn->setProperty("bitSet", bitSet); btn->style()->unpolish(btn); btn->style()->polish(btn);
    }

    if (m_floatReadoutLabel) m_floatReadoutLabel->setText(calc_engine::formatIeee754Readout(masked, m_floatValue, m_hasFloatValue));
    if (m_asciiReadoutLabel) m_asciiReadoutLabel->setText(calc_engine::formatAsciiReadout(masked, m_wordWidth));
    m_updatingViews = false;
}

void ProgrammerCalculatorDialog::clampToAvailableGeometry(const QRect& availGeometry) {
    QRect avail = availGeometry;
    if (!avail.isValid() || avail.isEmpty()) {
        if (QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen()) {
            avail = scr->availableGeometry();
        }
    }
    if (!avail.isValid() || avail.isEmpty()) {
        avail = QRect(0, 0, 1280, 720);
    }
    const int minW = (std::min)(560, (std::max)(360, avail.width() - 48));
    const int minH = (std::min)(440, (std::max)(320, avail.height() - 48));
    setMinimumSize(minW, minH);
    const int initW = (std::min)(780, (std::max)(minW, avail.width() - 32));
    const int initH = (std::min)(700, (std::max)(minH, avail.height() - 48));
    resize(initW, initH);
}

void ProgrammerCalculatorDialog::updateScaledMetrics() {
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFontMetrics codeFm(codeF);
    const QFontMetrics uiFm(uiF);

    const int ctrlH = (std::max)(26, codeFm.height() + 8);
    const int bitW = (std::max)(20, codeFm.horizontalAdvance(QStringLiteral("0")) + 12);
    const int bitH = (std::max)(22, codeFm.height() + 6);
    const int radixW = (std::max)(44, codeFm.horizontalAdvance(QStringLiteral("HEX")) + 16);
    const int ansW = (std::max)(50, codeFm.horizontalAdvance(QStringLiteral("ANS")) + 18);
    const int copyW = (std::max)(64, uiFm.horizontalAdvance(tr("Copied!")) + 18);
    const int padH = (std::max)(32, codeFm.height() + 14);

    for (QPushButton* btn : {m_width64Btn, m_width32Btn, m_width16Btn, m_width8Btn, m_bswapBtn}) {
        if (btn) btn->setMinimumHeight(ctrlH);
    }
    for (QLineEdit* ed : {m_hexEdit, m_decEdit, m_octEdit, m_binEdit, m_exprEdit}) {
        if (ed) ed->setMinimumHeight(ctrlH);
    }
    for (QPushButton* btn : m_copyButtons) {
        if (btn) btn->setMinimumSize(copyW, ctrlH);
    }
    for (QPushButton* btn : m_bitButtons) {
        if (btn) btn->setMinimumSize(bitW, bitH);
    }
    for (QPushButton* btn : {m_radixDecBtn, m_radixHexBtn, m_radixOctBtn, m_radixBinBtn}) {
        if (btn) btn->setMinimumSize(radixW, ctrlH);
    }
    if (m_ansBtn) m_ansBtn->setMinimumSize(ansW, ctrlH);
    for (QPushButton* btn : m_padButtons) {
        if (btn) btn->setMinimumHeight(padH);
    }
}

void ProgrammerCalculatorDialog::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const QString codeCss = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiCss = gridlock::core::ThemeManager::uiFontCssStack();
    const qreal codePt = (codeF.pointSizeF() > 0.0) ? codeF.pointSizeF() : 9.5;
    const qreal inputPt = (std::max)(8.0, codePt - 0.5);
    const qreal digitPt = (std::max)(8.5, codePt);
    const qreal evalPt = (std::max)(9.5, codePt + 1.0);
    const qreal idxPt = (std::max)(7.0, codePt - 2.0);
    const qreal metaPt = (std::max)(7.5, codePt - 1.0);
    const QString digitBg = pal.isDark ? QColor(pal.surfaceHex).lighter(118).name()
                                       : QColor(pal.surfaceHex).darker(108).name();

    QString qss = QStringLiteral(
                      "QDialog#ProgrammerCalculatorDialog, QScrollArea#calcContentScrollArea, "
                      "QScrollArea#calcContentScrollArea > QWidget > QWidget { background: %1; color: %2; font-family: %9; }"
                      "QGroupBox { background: %3; border: 1px solid %4; border-radius: 5px; margin-top: 8px; padding-top: 8px; font-weight: 600; color: %2; }"
                      "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; padding: 0 6px; color: %5; }"
                      "QLineEdit { background: %6; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 6px; }"
                      "QLineEdit:focus { border: 1.5px solid %5; }"
                      "QPushButton { background: %7; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 6px; }"
                      "QPushButton[calcRole] { padding: 4px 8px; margin: 1px; }"
                      "QPushButton:hover { border: 1px solid %5; }"
                      "QPushButton:focus { border: 1.5px solid %5; outline: none; }"
                      "QLabel#calcBitIndexLabel, QLabel#calcFloatLabel, QLabel#calcAsciiLabel, QLabel#calcExprStatusLabel { color: %8; }")
                      .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, pal.accentHex,
                           pal.inputHex, pal.surfaceHex, pal.mutedTextHex, uiCss);

    qss += QStringLiteral(
               " QLineEdit[invalidInput=\"true\"] { border: 1.5px solid %1; }"
               " QPushButton[calcRole=\"digit\"], QPushButton[calcRole=\"hex\"] { background: %2; font-weight: bold; }"
               " QPushButton[calcRole=\"eval\"] { background: %3; color: %4; font-weight: bold; border: 1px solid %3; }"
               " QPushButton:checked, QPushButton[bitSet=\"true\"] { background: %3; color: %4; font-weight: bold; border: 1px solid %3; }"
               " QPushButton:disabled { background: %5; color: %6; border: 1px solid %7; }")
               .arg(pal.errorHex, digitBg, pal.accentHex, pal.accentTextHex,
                    pal.disabledBgHex, pal.disabledTextHex, pal.borderHex);

    qss += QStringLiteral(
               " QLineEdit, QPushButton { font-family: %1; font-size: %2pt; }"
               " QPushButton[calcRole=\"digit\"], QPushButton[calcRole=\"hex\"] { font-size: %3pt; }"
               " QPushButton[calcRole=\"eval\"] { font-size: %4pt; }"
               " QLabel#calcBitIndexLabel { font-family: %1; font-size: %5pt; }"
               " QLabel#calcFloatLabel, QLabel#calcAsciiLabel, QLabel#calcExprStatusLabel { font-family: %1; font-size: %6pt; }")
               .arg(codeCss, QString::number(inputPt, 'f', 1), QString::number(digitPt, 'f', 1),
                    QString::number(evalPt, 'f', 1), QString::number(idxPt, 'f', 1),
                    QString::number(metaPt, 'f', 1));

    setStyleSheet(qss);
    updateScaledMetrics();
}

}  // namespace gridlock::ui
