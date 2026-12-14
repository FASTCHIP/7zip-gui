// RC9 lane D. Included by native.cpp inside fs7 after archive_update.inc.
// Nested single-volume 7z/ZIP chains (1..3 levels) are edited bottom-up on
// private copies. Only the last call touches the real outer file, and that
// call carries the single ready/commit barrier.
// Every layer may be encrypted with the one password supplied in the request.
// The password reaches only the engine's stdin and is never stored.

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
        struct stat s {};
        if (!::lstat((info.absolutePath() + "/" + name).toUtf8(), &s) && S_ISREG(s.st_mode))
            check(false, "readonly");
    }
}

Obj changeNested(const Str &file, const Obj &r) {
    const QFileInfo original(file);
    const Str type = original.suffix().toLower();
    check((type == "7z" || type == "zip") && original.canonicalFilePath() == file && remember(file),
          "readonly");
    const Str outerRev = r["revision"].toString();

    const auto st = inputs.value(file).value;
    check(st.st_nlink == 1 && st.st_uid == geteuid() && !(st.st_mode & 07000) && st.st_size <= maxBytes,
          "readonly");
    // Dispatch is coordinator-only: no internal switch may arrive from worker JSON.
    check(!r.contains("internal") && !r.contains("child") && !r.contains("replacement"), "readonly");
    const Str pw = r["password"].toString();
    check((pw.isEmpty() && !r["protected"].toBool()) || (!pw.isEmpty() && r["protected"].toBool()),
          "readonly");
    check(!pw.contains('\r') && !pw.contains('\n') && !pw.contains(QChar(0)) && pw.toUtf8().size() <= 1024,
          "password");
    const Str action = r["action"].toString();
    check(List{"rename", "delete", "create", "mkdir", "edit", "add"}.contains(action), "format");
    const List chain = strings(r["chain"]);
    check(chain.size() >= 1 && chain.size() <= 3, "limit");
    for (const auto &member : chain) {
        legalMember(member);
        const Str suffix = QFileInfo(member).suffix().toLower();
        check(suffix == "7z" || suffix == "zip", "readonly");
    }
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
    QTemporaryDir session(parentPath + "/.7zip-layer-XXXXXX");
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
    QVector<bool> secured; // per opened container: wholly encrypted payload
    bool innerSecured = false;
    for (int depth = 0; depth < chain.size(); ++depth) {
        const Str member = chain.at(depth);
        Archive layer;
        layer.open(container, pw, 50000);
        const Entry *hit = nullptr;
        for (const auto &e : layer.entries)
            if (e.path == member) {
                hit = &e;
                break;
            }
        check(hit != nullptr && !hit->folder, "changed");
        check(!hit->link && hit->size >= 0, "readonly");
        // An encrypted layer is opened only with an explicit password.
        check(!hit->encrypted || !pw.isEmpty(), "password");
        innerSecured = hit->encrypted;
        secured.append(!pw.isEmpty() && securedLayer(layer));
        const qint64 size = hit->size;
        const Str folder = session.path() + Str("/level-%1").arg(depth);
        check(QDir().mkdir(folder), "io");
        const qint64 room = qMin(budget, QStorageInfo(folder).bytesAvailable() - (64LL << 20));
        check(size <= room, "limit");
        layer.unpack(pw, folder, List{member}, room, 50000);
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
    // A password that opens nothing is refused instead of being silently dropped.
    bool anySecured = innerSecured;
    for (bool flag : secured)
        anySecured = anySecured || flag;
    check(pw.isEmpty() || anySecured, "readonly");
    Obj request = r;
    request.remove("chain");
    request.remove("workspace");
    request["revision"] = revision(container);
    // A plain innermost layer must not inherit the password: inventory() then
    // requires every entry to be encrypted, which a plain archive is not.
    if (!innerSecured) {
        request.remove("password");
        request.remove("protected");
    }
    const Obj edited = changeArchive(container, request, true, false, nullptr, false, true);
    const QJsonValue items = edited.value("items"), summary = edited.value("summary");
    inputs.remove(container);
    check(remember(container), "changed");
    // Rewrap bottom-up: every intermediate archive is private, so no barrier is due.
    Str child = container;
    for (int depth = chain.size() - 1; depth >= 1; --depth) {
        const Str parent = layers.at(depth - 1);
        Obj rewrap{{"action", "replace-child"},
                   {"members", Arr{chain.at(depth)}},
                   {"replacement", child},
                   {"revision", revision(parent)}};
        if (secured.at(depth)) {
            rewrap["password"] = pw;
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
    if (secured.at(0)) {
        outer["password"] = pw;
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