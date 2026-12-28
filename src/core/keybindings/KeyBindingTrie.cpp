/**
 * @file KeyBindingTrie.cpp
 * @brief Implementation of arbitrary-depth KeyBindingTrie prefix resolution, auto-categorization,
 *        context overlap checks, cycle-safe reparenting, and subtree cloning.
 */

#include "KeyBindingTrie.hpp"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace gridlock::core::keybindings {
namespace {

bool isEditorSubContext(QStringView ctx) noexcept {
  return ctx.compare(u"Editor", Qt::CaseInsensitive) == 0 ||
         ctx.compare(u"Editor Normal", Qt::CaseInsensitive) == 0 ||
         ctx.compare(u"Editor Emacs", Qt::CaseInsensitive) == 0 ||
         ctx.compare(u"Editor Visual", Qt::CaseInsensitive) == 0 ||
         ctx.compare(u"Editor Org", Qt::CaseInsensitive) == 0;
}

bool isEmacsContext(QStringView ctx) noexcept {
  return ctx.compare(u"Editor Emacs", Qt::CaseInsensitive) == 0;
}

QString sanitizeIdToken(const QString& hint) {
  QString out = hint.trimmed().toLower();
  out.replace(QRegularExpression(QStringLiteral("[^a-z0-9._-]+")), QStringLiteral("_"));
  out.remove(QRegularExpression(QStringLiteral("^_+|_+$")));
  return out.isEmpty() ? QStringLiteral("kb") : out;
}

void collectAllIds(const KeyBindingNode* node, QSet<QString>& ids) {
  if (!node) return;
  if (!node->id.isEmpty()) ids.insert(node->id);
  for (const auto& ch : node->children) collectAllIds(ch.get(), ids);
}

KeyBindingNode* findByIdRec(KeyBindingNode* node, const QString& id) noexcept {
  if (!node) return nullptr;
  if (!node->isVirtualRoot() && node->id == id) return node;
  for (const auto& ch : node->children) {
    if (KeyBindingNode* found = findByIdRec(ch.get(), id)) return found;
  }
  return nullptr;
}

void collectNodesRec(const KeyBindingNode* node,
                     std::vector<const KeyBindingNode*>& out,
                     bool actionsOnly,
                     bool includeDisabled) {
  if (!node) return;
  if (!node->isVirtualRoot()) {
    if (!includeDisabled && !node->enabled) return;
    if (!actionsOnly || node->isExecutable()) {
      out.push_back(node);
    }
  }
  for (const auto& ch : node->children) {
    collectNodesRec(ch.get(), out, actionsOnly, includeDisabled);
  }
}

void sortChildPointers(std::vector<const KeyBindingNode*>& list, bool caseSensitive) {
  std::stable_sort(list.begin(), list.end(), [caseSensitive](const KeyBindingNode* a, const KeyBindingNode* b) {
    if (!a || !b) return a < b;
    const QString ka = a->stroke.toDisplayString(caseSensitive);
    const QString kb = b->stroke.toDisplayString(caseSensitive);
    const int cmp = ka.compare(kb, Qt::CaseInsensitive);
    if (cmp != 0) return cmp < 0;
    return ka < kb;
  });
}

}  // namespace

KeyBindingTrie::KeyBindingTrie() : m_root(std::make_unique<KeyBindingNode>()) {
  m_root->id = QStringLiteral("__root__");
  m_root->type = KeyBindingNodeType::Category;
  m_root->enabled = true;
}

KeyBindingTrie::KeyBindingTrie(const KeyBindingTrie& other)
    : m_root(other.m_root ? other.m_root->deepClone(nullptr) : std::make_unique<KeyBindingNode>()),
      m_nextIdCounter(other.m_nextIdCounter) {
  if (m_root && m_root->id.isEmpty()) m_root->id = QStringLiteral("__root__");
}

KeyBindingTrie& KeyBindingTrie::operator=(const KeyBindingTrie& other) {
  if (this == &other) return *this;
  m_root = other.m_root ? other.m_root->deepClone(nullptr) : std::make_unique<KeyBindingNode>();
  if (m_root && m_root->id.isEmpty()) m_root->id = QStringLiteral("__root__");
  m_nextIdCounter = other.m_nextIdCounter;
  return *this;
}

void KeyBindingTrie::clear() {
  if (!m_root) m_root = std::make_unique<KeyBindingNode>();
  m_root->id = QStringLiteral("__root__");
  m_root->children.clear();
  m_nextIdCounter = 1;
}

KeyBindingTrie KeyBindingTrie::clone() const {
  return KeyBindingTrie(*this);
}

QString KeyBindingTrie::normalizeContext(const QString& rawContext) {
  const QString t = rawContext.trimmed();
  if (t.isEmpty() || t.compare(QStringLiteral("global"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Global");
  }
  if (t.compare(QStringLiteral("editor"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Editor");
  }
  if (t.compare(QStringLiteral("editor normal"), Qt::CaseInsensitive) == 0 ||
      t.compare(QStringLiteral("normal"), Qt::CaseInsensitive) == 0 ||
      t.compare(QStringLiteral("vim"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Editor Normal");
  }
  if (t.compare(QStringLiteral("editor emacs"), Qt::CaseInsensitive) == 0 ||
      t.compare(QStringLiteral("emacs"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Editor Emacs");
  }
  if (t.compare(QStringLiteral("editor org"), Qt::CaseInsensitive) == 0 ||
      t.compare(QStringLiteral("org"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Editor Org");
  }
  if (t.compare(QStringLiteral("debugger"), Qt::CaseInsensitive) == 0 ||
      t.compare(QStringLiteral("debug"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Debugger");
  }
  if (t.compare(QStringLiteral("disassembly"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Disassembly");
  }
  if (t.compare(QStringLiteral("terminal"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("Terminal");
  }
  return t;
}

bool KeyBindingTrie::contextsOverlap(const QString& ctxA, const QString& ctxB) noexcept {
  const QString a = normalizeContext(ctxA);
  const QString b = normalizeContext(ctxB);
  if (a.compare(b, Qt::CaseInsensitive) == 0) return true;
  if (a.compare(QStringLiteral("Global"), Qt::CaseInsensitive) == 0 ||
      b.compare(QStringLiteral("Global"), Qt::CaseInsensitive) == 0) {
    return true;
  }
  if (a.compare(QStringLiteral("Editor"), Qt::CaseInsensitive) == 0 && isEditorSubContext(b)) {
    return true;
  }
  if (b.compare(QStringLiteral("Editor"), Qt::CaseInsensitive) == 0 && isEditorSubContext(a)) {
    return true;
  }
  return false;
}

bool KeyBindingTrie::contextMatches(const QString& bindingContext,
                                    const QString& activeContext,
                                    bool suppressInEmacs) noexcept {
  const QString bind = normalizeContext(bindingContext);
  const QString active = normalizeContext(activeContext);
  if (suppressInEmacs && isEmacsContext(active)) return false;
  if (bind.compare(QStringLiteral("Global"), Qt::CaseInsensitive) == 0) return true;
  if (bind.compare(active, Qt::CaseInsensitive) == 0) return true;
  if (bind.compare(QStringLiteral("Editor"), Qt::CaseInsensitive) == 0 && isEditorSubContext(active)) {
    return true;
  }
  return false;
}

QString KeyBindingTrie::allocateUniqueId(const QString& hint) const {
  QSet<QString> existing;
  collectAllIds(m_root.get(), existing);
  const QString base = sanitizeIdToken(hint);
  if (!hint.trimmed().isEmpty() && !existing.contains(base)) return base;
  while (true) {
    const QString candidate = QStringLiteral("%1_%2").arg(base).arg(m_nextIdCounter++);
    if (!existing.contains(candidate)) return candidate;
  }
}

KeyBindingNode* KeyBindingTrie::findDirectChild(KeyBindingNode* parent,
                                                const KeyStroke& stroke,
                                                const QString& context,
                                                bool caseSensitive,
                                                bool allowContextSpecific) const noexcept {
  if (!parent) return nullptr;
  const QString normCtx = context.trimmed().isEmpty() ? QString() : normalizeContext(context);

  // Pass 1: exact stroke + exact context match.
  for (const auto& ch : parent->children) {
    if (!ch || !ch->stroke.matches(stroke, caseSensitive)) continue;
    if (normCtx.isEmpty() || normalizeContext(ch->context).compare(normCtx, Qt::CaseInsensitive) == 0) {
      return ch.get();
    }
  }
  // Pass 2: if context-specific siblings are disabled, match any child with the same stroke.
  if (!allowContextSpecific) {
    for (const auto& ch : parent->children) {
      if (ch && ch->stroke.matches(stroke, caseSensitive)) return ch.get();
    }
  }
  return nullptr;
}

KeyBindingNode* KeyBindingTrie::ensurePrefix(const KeySequence& seq,
                                             KeyBindingNodeType terminalType,
                                             const QString& displayName,
                                             const QString& context,
                                             bool caseSensitive,
                                             bool allowContextSpecific,
                                             bool markAutoGenerated) {
  if (seq.empty() || !m_root) return nullptr;
  const QString normCtx = normalizeContext(context);
  KeyBindingNode* cur = m_root.get();
  for (size_t i = 0; i < seq.size(); ++i) {
    const KeyStroke& ks = seq[i];
    if (!ks.isValid()) return nullptr;
    const bool isLast = (i + 1 == seq.size());
    const bool isRootEdge = (i == 0);

    // For intermediate prefixes, prefer reusing an existing Leader/Category node at that stroke
    // (including a Global category that houses sub-context actions like Ctrl+X or Space).
    KeyBindingNode* next = nullptr;
    for (const auto& ch : cur->children) {
      if (!ch || !ch->stroke.matches(ks, caseSensitive)) continue;
      if (!isLast && (ch->type == KeyBindingNodeType::Leader || ch->type == KeyBindingNodeType::Category)) {
        if (!allowContextSpecific || normalizeContext(ch->context) == normCtx ||
            normalizeContext(ch->context) == QLatin1String("Global")) {
          next = ch.get();
          break;
        }
      }
      if (isLast && (!allowContextSpecific || normalizeContext(ch->context) == normCtx)) {
        next = ch.get();
        break;
      }
    }

    if (!next) {
      auto created = std::make_unique<KeyBindingNode>();
      created->id = allocateUniqueId(ks.toPortableString());
      created->stroke = ks;
      created->parent = cur;
      created->context = isLast ? normCtx : QStringLiteral("Global");
      created->enabled = true;
      if (isLast) {
        created->type = terminalType;
        created->displayName = displayName.trimmed().isEmpty() ? ks.toDisplayString(caseSensitive) : displayName.trimmed();
        created->autoGenerated = markAutoGenerated;
      } else {
        created->type = isRootEdge ? KeyBindingNodeType::Leader : KeyBindingNodeType::Category;
        created->displayName = ks.toDisplayString(caseSensitive);
        created->autoGenerated = true;
      }
      next = created.get();
      cur->children.push_back(std::move(created));
    } else if (isLast) {
      if (next->type != KeyBindingNodeType::Action) {
        next->type = terminalType;
      }
      if (!displayName.trimmed().isEmpty() && (!markAutoGenerated || next->autoGenerated || next->displayName.isEmpty())) {
        next->displayName = displayName.trimmed();
      }
      if (!markAutoGenerated) {
        next->autoGenerated = false;
      }
    }
    cur = next;
  }
  return cur;
}

KeyBindingNode* KeyBindingTrie::insertSequence(const KeySequence& seq,
                                               const KeyBindingNode& spec,
                                               bool caseSensitive,
                                               bool allowContextSpecific,
                                               QString* outError) {
  if (seq.empty()) {
    if (outError) *outError = QStringLiteral("Key sequence cannot be empty.");
    return nullptr;
  }
  for (const auto& ks : seq) {
    if (!ks.isValid()) {
      if (outError) *outError = QStringLiteral("Key sequence contains an invalid keystroke.");
      return nullptr;
    }
  }

  const QString normCtx = normalizeContext(spec.context);
  KeyBindingNode* parent = m_root.get();
  if (seq.size() > 1) {
    KeySequence prefix(seq.begin(), seq.end() - 1);
    // Walk or synthesize intermediate categories without clobbering user-named categories or executable nodes.
    for (size_t i = 0; i < prefix.size(); ++i) {
      const KeyStroke& ks = prefix[i];
      KeyBindingNode* found = nullptr;
      for (const auto& ch : parent->children) {
        if (!ch || !ch->stroke.matches(ks, caseSensitive)) continue;
        if (!allowContextSpecific ||
            normalizeContext(ch->context) == normCtx ||
            normalizeContext(ch->context) == QLatin1String("Global") ||
            ch->type == KeyBindingNodeType::Leader ||
            ch->type == KeyBindingNodeType::Category) {
          found = ch.get();
          break;
        }
      }
      if (!found) {
        auto cat = std::make_unique<KeyBindingNode>();
        cat->id = allocateUniqueId(ks.toPortableString());
        cat->type = (i == 0) ? KeyBindingNodeType::Leader : KeyBindingNodeType::Category;
        cat->stroke = ks;
        cat->displayName = ks.toDisplayString(caseSensitive);
        cat->context = QStringLiteral("Global");
        cat->enabled = true;
        cat->autoGenerated = true;
        cat->parent = parent;
        found = cat.get();
        parent->children.push_back(std::move(cat));
      }
      parent = found;
    }
  }

  const KeyStroke& leafStroke = seq.back();
  KeyBindingNode* existing = findDirectChild(parent, leafStroke, normCtx, caseSensitive, allowContextSpecific);
  if (existing) {
    if (!spec.id.trimmed().isEmpty() && findById(spec.id.trimmed()) == nullptr) {
      existing->id = spec.id.trimmed();
    }
    existing->type = spec.type;
    existing->stroke = leafStroke;
    existing->displayName = spec.displayName.trimmed().isEmpty()
                                ? leafStroke.toDisplayString(caseSensitive)
                                : spec.displayName.trimmed();
    existing->description = spec.description;
    existing->actionId = spec.actionId.trimmed();
    existing->actionArgs = spec.actionArgs;
    existing->snippetPrefix = spec.snippetPrefix;
    existing->isSnippet = spec.isSnippet;
    existing->context = normCtx;
    existing->suppressInEmacs = spec.suppressInEmacs;
    existing->enabled = spec.enabled;
    existing->autoGenerated = spec.autoGenerated;
    existing->unresolvedAction = spec.unresolvedAction;
    return existing;
  }

  auto leaf = std::make_unique<KeyBindingNode>();
  const QString desiredId = spec.id.trimmed();
  leaf->id = (!desiredId.isEmpty() && findById(desiredId) == nullptr)
                 ? desiredId
                 : allocateUniqueId(!spec.actionId.trimmed().isEmpty() ? spec.actionId : leafStroke.toPortableString());
  leaf->type = spec.type;
  leaf->stroke = leafStroke;
  leaf->displayName = spec.displayName.trimmed().isEmpty()
                          ? (spec.actionId.trimmed().isEmpty() ? leafStroke.toDisplayString(caseSensitive)
                                                               : spec.actionId.trimmed())
                          : spec.displayName.trimmed();
  leaf->description = spec.description;
  leaf->actionId = spec.actionId.trimmed();
  leaf->actionArgs = spec.actionArgs;
  leaf->snippetPrefix = spec.snippetPrefix;
  leaf->isSnippet = spec.isSnippet;
  leaf->context = normCtx;
  leaf->suppressInEmacs = spec.suppressInEmacs;
  leaf->enabled = spec.enabled;
  leaf->autoGenerated = spec.autoGenerated;
  leaf->unresolvedAction = spec.unresolvedAction;
  leaf->parent = parent;
  KeyBindingNode* ptr = leaf.get();
  parent->children.push_back(std::move(leaf));
  return ptr;
}

KeyBindingNode* KeyBindingTrie::findById(const QString& nodeId) noexcept {
  if (nodeId.trimmed().isEmpty() || !m_root) return nullptr;
  return findByIdRec(m_root.get(), nodeId.trimmed());
}

const KeyBindingNode* KeyBindingTrie::findById(const QString& nodeId) const noexcept {
  if (nodeId.trimmed().isEmpty() || !m_root) return nullptr;
  return findByIdRec(m_root.get(), nodeId.trimmed());
}

KeyBindingNode* KeyBindingTrie::findNode(const KeySequence& seq,
                                         const QString& context,
                                         bool caseSensitive) noexcept {
  if (seq.empty() || !m_root) return nullptr;
  const QString normCtx = context.trimmed().isEmpty() ? QString() : normalizeContext(context);
  KeyBindingNode* cur = m_root.get();
  for (size_t i = 0; i < seq.size(); ++i) {
    const bool isLast = (i + 1 == seq.size());
    KeyBindingNode* next = nullptr;
    for (const auto& ch : cur->children) {
      if (!ch || !ch->stroke.matches(seq[i], caseSensitive)) continue;
      if (isLast && !normCtx.isEmpty()) {
        if (normalizeContext(ch->context).compare(normCtx, Qt::CaseInsensitive) == 0) {
          next = ch.get();
          break;
        }
      } else {
        if (!next) next = ch.get();
        if (!normCtx.isEmpty() && normalizeContext(ch->context).compare(normCtx, Qt::CaseInsensitive) == 0) {
          next = ch.get();
          break;
        }
      }
    }
    if (!next) return nullptr;
    cur = next;
  }
  return cur;
}

const KeyBindingNode* KeyBindingTrie::findNode(const KeySequence& seq,
                                               const QString& context,
                                               bool caseSensitive) const noexcept {
  return const_cast<KeyBindingTrie*>(this)->findNode(seq, context, caseSensitive);
}

bool KeyBindingTrie::subtreeHasActiveExecutable(const KeyBindingNode* node,
                                                const QString& activeContext,
                                                bool includeDisabled) const noexcept {
  if (!node) return false;
  for (const auto& ch : node->children) {
    if (!ch) continue;
    if (!includeDisabled && !ch->enabled) continue;
    if (ch->isExecutable() &&
        (activeContext.isEmpty() || contextMatches(ch->context, activeContext, ch->suppressInEmacs))) {
      return true;
    }
    if (subtreeHasActiveExecutable(ch.get(), activeContext, includeDisabled)) {
      return true;
    }
  }
  return false;
}

std::vector<const KeyBindingNode*> KeyBindingTrie::immediateChildren(const KeyBindingNode* parent,
                                                                     const QString& activeContext,
                                                                     bool sortAlphabetically,
                                                                     bool includeDisabled) const {
  const KeyBindingNode* src = parent ? parent : m_root.get();
  std::vector<const KeyBindingNode*> out;
  if (!src) return out;
  for (const auto& ch : src->children) {
    if (!ch) continue;
    if (!includeDisabled && !ch->enabled) continue;
    if (!activeContext.isEmpty()) {
      const bool selfOk = ch->isExecutable() && contextMatches(ch->context, activeContext, ch->suppressInEmacs);
      const bool subOk = subtreeHasActiveExecutable(ch.get(), activeContext, includeDisabled);
      if (!selfOk && !subOk) continue;
    }
    out.push_back(ch.get());
  }
  if (sortAlphabetically) {
    sortChildPointers(out, true);
  }
  return out;
}

KeyTrieResolveResult KeyBindingTrie::resolve(const KeySequence& seq,
                                             const QString& activeContext,
                                             bool caseSensitive,
                                             bool sortAlphabetically,
                                             bool includeDisabled) const {
  KeyTrieResolveResult res;
  if (seq.empty() || !m_root) return res;

  // Walk matching candidates; support context-specific sibling nodes cleanly by preferring
  // an exact activeContext match over a Global fallback at each step.
  const KeyBindingNode* cur = m_root.get();
  for (size_t i = 0; i < seq.size(); ++i) {
    const KeyStroke& ks = seq[i];
    const KeyBindingNode* best = nullptr;
    int bestRank = -1;
    for (const auto& ch : cur->children) {
      if (!ch || !ch->stroke.matches(ks, caseSensitive)) continue;
      if (!includeDisabled && !ch->enabled) continue;
      const bool selfMatches = ch->isExecutable() && contextMatches(ch->context, activeContext, ch->suppressInEmacs);
      const bool subMatches = subtreeHasActiveExecutable(ch.get(), activeContext, includeDisabled);
      if (!selfMatches && !subMatches) continue;
      const bool exactCtx = normalizeContext(ch->context).compare(normalizeContext(activeContext), Qt::CaseInsensitive) == 0;
      const int rank = (exactCtx ? 4 : 0) + (selfMatches ? 2 : 0) + (subMatches ? 1 : 0);
      if (rank > bestRank) {
        bestRank = rank;
        best = ch.get();
      }
    }
    if (!best) return res;
    cur = best;
  }

  res.node = cur;
  res.breadcrumbs = cur->breadcrumbLabels(caseSensitive);
  res.immediateChildren = immediateChildren(cur, activeContext, sortAlphabetically, includeDisabled);

  const bool selfExec = cur->isExecutable() && contextMatches(cur->context, activeContext, cur->suppressInEmacs);
  const bool hasKids = !res.immediateChildren.empty();
  if (selfExec && hasKids) {
    res.kind = KeySequenceMatchKind::Ambiguous;
  } else if (selfExec) {
    res.kind = KeySequenceMatchKind::Action;
  } else if (hasKids) {
    res.kind = KeySequenceMatchKind::Prefix;
  } else {
    res.kind = KeySequenceMatchKind::None;
    res.node = nullptr;
  }
  return res;
}

bool KeyBindingTrie::moveNode(const QString& nodeId, const QString& newParentId, QString* outError) {
  KeyBindingNode* node = findById(nodeId);
  if (!node || !node->parent) {
    if (outError) *outError = QStringLiteral("Source keybinding node '%1' was not found.").arg(nodeId);
    return false;
  }
  KeyBindingNode* newParent = newParentId.trimmed().isEmpty() ? m_root.get() : findById(newParentId);
  if (!newParent) {
    if (outError) *outError = QStringLiteral("Target parent node '%1' was not found.").arg(newParentId);
    return false;
  }
  if (node == newParent || node->isAncestorOf(newParent)) {
    if (outError) *outError = QStringLiteral("Cannot move a keybinding node into itself or its own descendant.");
    return false;
  }
  if (node->parent == newParent) return true;

  KeyBindingNode* oldParent = node->parent;
  auto& oldVec = oldParent->children;
  auto it = std::find_if(oldVec.begin(), oldVec.end(), [node](const auto& p) { return p.get() == node; });
  if (it == oldVec.end()) return false;

  std::unique_ptr<KeyBindingNode> owned = std::move(*it);
  oldVec.erase(it);
  owned->parent = newParent;
  if (newParent == m_root.get() && owned->type == KeyBindingNodeType::Category) {
    owned->type = KeyBindingNodeType::Leader;
  } else if (newParent != m_root.get() && owned->type == KeyBindingNodeType::Leader) {
    owned->type = KeyBindingNodeType::Category;
  }
  newParent->children.push_back(std::move(owned));
  return true;
}

void KeyBindingTrie::assignFreshIdsRecursive(KeyBindingNode* node) {
  if (!node) return;
  node->id = allocateUniqueId(node->id);
  for (const auto& ch : node->children) {
    assignFreshIdsRecursive(ch.get());
  }
}

KeyBindingNode* KeyBindingTrie::duplicateNode(const QString& nodeId,
                                              const KeyStroke& newStroke,
                                              bool caseSensitive,
                                              QString* outError) {
  KeyBindingNode* src = findById(nodeId);
  if (!src || !src->parent) {
    if (outError) *outError = QStringLiteral("Keybinding node '%1' was not found.").arg(nodeId);
    return nullptr;
  }
  if (!newStroke.isValid()) {
    if (outError) *outError = QStringLiteral("Replacement keystroke for duplicate node is invalid.");
    return nullptr;
  }
  for (const auto& sib : src->parent->children) {
    if (sib && sib->stroke.matches(newStroke, caseSensitive) &&
        contextsOverlap(sib->context, src->context)) {
      if (outError) *outError = QStringLiteral("Target keystroke '%1' is already bound under this parent.").arg(newStroke.toDisplayString(caseSensitive));
      return nullptr;
    }
  }
  auto cloned = src->deepClone(src->parent);
  cloned->stroke = newStroke;
  assignFreshIdsRecursive(cloned.get());
  KeyBindingNode* ptr = cloned.get();
  src->parent->children.push_back(std::move(cloned));
  return ptr;
}

bool KeyBindingTrie::removeNode(const QString& nodeId, bool pruneEmptyAutoCategories) {
  KeyBindingNode* node = findById(nodeId);
  if (!node || !node->parent) return false;
  KeyBindingNode* curParent = node->parent;
  auto& vec = curParent->children;
  auto it = std::find_if(vec.begin(), vec.end(), [node](const auto& p) { return p.get() == node; });
  if (it == vec.end()) return false;
  vec.erase(it);

  if (pruneEmptyAutoCategories) {
    while (curParent && !curParent->isVirtualRoot() && curParent->autoGenerated &&
           !curParent->isExecutable() && curParent->children.empty()) {
      KeyBindingNode* gp = curParent->parent;
      if (!gp) break;
      auto& gpVec = gp->children;
      auto git = std::find_if(gpVec.begin(), gpVec.end(), [curParent](const auto& p) { return p.get() == curParent; });
      if (git == gpVec.end()) break;
      gpVec.erase(git);
      curParent = gp;
    }
  }
  return true;
}

std::vector<const KeyBindingNode*> KeyBindingTrie::rootNodes() const {
  std::vector<const KeyBindingNode*> out;
  if (!m_root) return out;
  out.reserve(m_root->children.size());
  for (const auto& ch : m_root->children) {
    if (ch) out.push_back(ch.get());
  }
  return out;
}

std::vector<const KeyBindingNode*> KeyBindingTrie::allActionNodes(bool includeDisabled) const {
  std::vector<const KeyBindingNode*> out;
  collectNodesRec(m_root.get(), out, true, includeDisabled);
  return out;
}

std::vector<const KeyBindingNode*> KeyBindingTrie::allNodes() const {
  std::vector<const KeyBindingNode*> out;
  collectNodesRec(m_root.get(), out, false, true);
  return out;
}

}  // namespace gridlock::core::keybindings
