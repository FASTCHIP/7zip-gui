// RC9 lane D. Included by native.cpp inside fs7 after archive_update.inc.
// Nested single-volume 7z/ZIP chains (1..3 levels) are edited bottom-up on
// private copies. Only the last call touches the real outer file, and that
// call carries the single ready/commit barrier.
// Every layer may be encrypted with its own password. The request carries
// either the legacy single password (one secret for every encrypted level) or
// one positional key per level, level 0 being the outer file. Keys reach only
// the engine's stdin and are never stored, logged or put into an argument list.
#include "nested_keys.h"

// An archive is "secured" here when every payload entry is encrypted, which is
// exactly the shape inventory() can verify again after a rewrap.
static bool securedLayer(const Archive &layer) {
    bool locked = false;
    for (const auto &e : layer.entries) {
        if (e.folder)
            continue;
        if (e.size > 0 && !e.encrypted)
            return false;
        locked |= e.encrypted;
    }
    return locked;
}

Str nestedHead(const Str &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return Str();
    const QByteArray head = f.read(8);
    if (head.startsWith(QByteArray::fromHex("377abcaf271c")))
        return "7z";
    if (head.startsWith(QByteArray::fromHex("504b0304")) || head.startsWith(QByteArray::fromHex("504b0506")))
        return "zip";
    return Str();
}

// A split set looks editable by its tail name. Treat any volume sibling as read-only.
void nestedVolumes(const Str &file) {
    const QFileInfo info(file);
    const QRegularExpression volume(
        "^" + QRegularExpression::escape(info.completeBaseName()) + "(\\.(7z|zip))?\\.(z[0-9]{2}|[0-9]{3})$",
        QRegularExpression::CaseInsensitiveOption);
    for (const auto &name : children(info.absolutePath())) {
        if (name == info.fileName() || !volume.match(name).hasMatch())
            continue;
        SezStat s {};
        if (!::sez_lstat((info.absolutePath() + "/" + name).toUtf8(), &s) && S_ISREG(s.st_mode))
            check(false, "readonly");
    }
}

// The engine reports a wrong AES key on ZIP payload as a generic failure, so a
// failed edit of an encrypted innermost layer is re-diagnosed on its smallest
// protected member: if the supplied key cannot reproduce it, the key is wrong.
// The probe is bounded and reads from the untouched private copy only.
static bool innerKeyWorks(Archive &layer, const Str &key) {
    const Entry *probe = nullptr;
    for (const auto &e : layer.entries)
        if (!e.folder && e.encrypted && e.size > 0 && e.size <= (1 << 20) &&
            (probe == nullptr || e.size < probe->size))
            probe = &e;
    if (probe == nullptr)
        return true; // nothing small enough to judge without a full pass
    QByteArray bytes;
    try {
        layer.unpack(key, {}, List{probe->path}, 1 << 20, 50000, &bytes);
    } catch (const char *) {
        return false;
    }
    return true;
}

Obj changeNested(const Str &file, const Obj &r) {
    const QFileInfo original(file);
    const Str type = original.suffix().toLower();
    check((type == "7z" || type == "zip") && original.canonicalFilePath() == file && remember(file),
          "readonly");
    const Str outerRev = r["revision"].toString();

    const auto st = inputs.value(file).value;
    check(st.st_nlink == 1 && st.st_uid == sez_geteuid() && !(st.st_mode & 07000) && st.st_size <= maxBytes,
          "readonly");
    // Dispatch is coordinator-only: no internal switch may arrive from worker JSON.
    check(!r.contains("internal") && !r.contains("child") && !r.contains("replacement"), "readonly");
    const Str action = r["action"].toString();
    check(List{"rename", "delete", "create", "mkdir", "edit", "add"}.contains(action), "format");
    const List chain = strings(r["chain"]);
    check(chain.size() >= 1 && chain.size() <= 3, "limit");
    for (const auto &member : chain) {
        legalMember(member);
        const Str suffix = QFileInfo(member).suffix().toLower();
        check(suffix == "7z" || suffix == "zip", "readonly");
    }
    // One key per level. Level 0 is the outer file itself and the last level is
    // the archive the user edits, matching the order of the chain. The legacy
    // single password still covers every encrypted level; positional keys must
    // cover the chain exactly and are never mixed with the legacy form.
    nestedkeys::Request keyRequest;
    keyRequest.levels = std::size_t(chain.size()) + 1;
    if (r.contains("password")) {
        keyRequest.hasPassword = true;
        keyRequest.password = r["password"].toString().toUtf8().toStdString();
    }
    if (r.contains("protected")) {
        keyRequest.hasProtected = true;
        keyRequest.protectedFlag = r["protected"].toBool();
    }
    if (r.contains("passwords")) {
        check(r["passwords"].isArray(), "readonly");
        keyRequest.hasPasswords = true;
        for (const auto &value : r["passwords"].toArray()) {
            check(value.isString(), "readonly");
            keyRequest.passwords.push_back(value.toString().toUtf8().toStdString());
        }
    }
    const nestedkeys::Plan keys = nestedkeys::plan(keyRequest);
    check(keys.code != nestedkeys::Code::limit, "limit");
    check(keys.code != nestedkeys::Code::format, "readonly");
    check(keys.code != nestedkeys::Code::password, "password");
    const auto keyAt = [&keys](std::size_t level) {
        return Str::fromUtf8(QByteArray::fromStdString(keys.keys.at(level)));
    };
    check(!outerRev.isEmpty() && revision(file) == outerRev, "changed");
    nestedVolumes(file);
    const Str parentPath = updateParent(file,r);
    if(action=="add"){
        for(const auto &src:strings(r["sources"])){
            const Str real=QFileInfo(src).canonicalFilePath();
            check(!real.isEmpty() && real!="/" && real!=file && !file.startsWith(real+"/"),"special");
            if(r.contains("workspace"))check(real!=parentPath && !real.startsWith(parentPath+"/"),"special");
        }
    }
    MarkedDir session(parentPath + "/.7zip-layer-XXXXXX");
    check(session.isValid() && QFileInfo(session.path()).canonicalFilePath() == session.path(), "readonly");
    ensureSpace(parentPath, st.st_size * 2);
    qint64 budget = maxBytes;
    if (r.contains("limit")) {
        const auto v = r.value("limit").toDouble(-1);
        check(v >= 1 && v <= double(maxBytes) && v == double(qint64(v)), "limit");
        budget = qint64(v);
    }
    // Descend read-only: one private directory per level, only the named member.
    Str container = file;
    List layers;
    QVector<bool> locked; // per level: wholly encrypted by that level's own table
    for (int depth = 0; depth < chain.size(); ++depth) {
        const Str member = chain.at(depth);
        const Str key = keyAt(std::size_t(depth));
        Archive layer;
        layer.open(container, key, 50000);
        const Entry *hit = nullptr;
        for (const auto &e : layer.entries)
            if (e.path == member) {
                hit = &e;
                break;
            }
        check(hit != nullptr && !hit->folder, "changed");
        check(!hit->link && hit->size >= 0, "readonly");
        // An encrypted layer is opened only with the key of that very level.
        check(!hit->encrypted || !key.isEmpty(), "password");
        check(!securedLayer(layer) || !key.isEmpty(), "password");
        locked.append(securedLayer(layer));
        const qint64 size = hit->size;
        const Str folder = session.path() + Str("/level-%1").arg(depth);
        check(QDir().mkdir(folder), "io");
        const qint64 room = qMin(budget, QStorageInfo(folder).bytesAvailable() - (64LL << 20));
        check(size <= room, "limit");
        layer.unpack(key, folder, List{member}, room, 50000);
        budget -= size;
        const QFileInfo info(folder + "/" + member);
        const Str real = info.canonicalFilePath();
        check(info.isFile() && !info.isSymLink() && !real.isEmpty() && real.startsWith(session.path() + "/"),
              "path");
        // Direct recursion guard: the extracted layer must not be the file it came from.
        check(real != QFileInfo(container).canonicalFilePath(), "path");
        check(nestedHead(real) == QFileInfo(member).suffix().toLower(), "readonly");
        verifyInputs();
        layers.append(real);
        container = real;
    }
    // The innermost layer is inspected on its own entry table: the encrypted
    // flag of the member that carried it says nothing about its real shape.
    bool innerAnyEncrypted = false;
    const Str innerKey = keyAt(std::size_t(chain.size()));
    Archive inner;
    inner.open(container, innerKey, 50000);
    for (const auto &e : inner.entries) {
        check(!e.link && e.size >= 0, "readonly");
        innerAnyEncrypted = innerAnyEncrypted || (!e.folder && e.encrypted);
    }
    locked.append(securedLayer(inner));
    check(!innerAnyEncrypted || !innerKey.isEmpty(), "password");
    // A key that opens nothing and a level left without a key are both refused
    // instead of being dropped or guessed.
    const nestedkeys::Plan audited = nestedkeys::audit(keys, std::vector<bool>(locked.begin(), locked.end()));
    check(audited.code != nestedkeys::Code::password, "password");
    check(audited.code != nestedkeys::Code::format, "readonly");
    Obj request = r;
    request.remove("chain");
    request.remove("workspace");
    request.remove("passwords");
    request["revision"] = revision(container);
    request.remove("password");
    request.remove("protected");
    // A plain innermost layer must not inherit a key: inventory() then requires
    // every entry to be encrypted, which a plain archive is not.
    if (locked.last()) {
        request["password"] = innerKey;
        request["protected"] = true;
    }
    Obj edited;
#ifdef _WIN32
    // Windows refuses to replace the container while the read-only archive
    // handle is open, so close it before the internal update.
    inner.close();
#endif
    try {
        edited = changeArchive(container, request, true, false, nullptr, false, true);
    } catch (const char *why) {
        // A generic engine failure on an encrypted layer with a supplied key is
        // only reported as a wrong key when a small protected member proves it.
#ifdef _WIN32
        if (qstrcmp(why, "backend") == 0 && locked.last()) {
            Archive probe;
            probe.open(container, innerKey, 50000);
            if (!innerKeyWorks(probe, innerKey))
                check(false, "password");
        }
#else
        if (qstrcmp(why, "backend") == 0 && locked.last() && !innerKeyWorks(inner, innerKey))
            check(false, "password");
#endif
        throw;
    }
    const QJsonValue items = edited.value("items"), summary = edited.value("summary");
    inputs.remove(container);
    check(remember(container), "changed");
    // Rewrap bottom-up: every intermediate archive is private, so no barrier is due.
    // Each level is sealed again with its own key only if it was encrypted before.
    Str child = container;
    for (int depth = chain.size() - 1; depth >= 1; --depth) {
        const Str parent = layers.at(depth - 1);
        Obj rewrap{{"action", "replace-child"},
                   {"members", Arr{chain.at(depth)}},
                   {"replacement", child},
                   {"revision", revision(parent)}};
        if (locked.at(depth)) {
            rewrap["password"] = keyAt(std::size_t(depth));
            rewrap["protected"] = true;
        }
        changeArchive(parent, rewrap, true, true, nullptr, false, true);
        inputs.remove(parent);
        check(remember(parent), "changed");
        child = parent;
    }
    verifyInputs();
    Obj outer{{"action", "replace-child"},
              {"members", Arr{chain.first()}},
              {"replacement", child},
              {"revision", outerRev}};
    if (locked.at(0)) {
        outer["password"] = keyAt(0);
        outer["protected"] = true;
    }
    if (r.contains("workspace"))
        outer["workspace"] = parentPath;
    const Obj committed = changeArchive(file, outer, false, true, nullptr, false, true);
    return {{"items", items},
            {"summary", summary},
            {"revision", committed.value("revision").toString(revision(file))},
            {"levels", chain.size()},
            {"chain", Arr::fromStringList(chain)}};
}