// Included by native.cpp inside fs7. All changes happen on a private sibling copy.
Arr archiveItems(const Archive &archive) {
    Arr list;
    for (const auto &e : archive.entries)
        list.append(
            Obj{{"path", e.path},
                {"size", qMax(0LL, e.size)},
                {"folder", e.folder},
                {"encrypted", e.encrypted},
                {"modified",
                 e.mtime ? QDateTime::fromSecsSinceEpoch(e.mtime).toString("yyyy-MM-dd HH:mm:ss") : Str()}});
    return list;
}

Obj archiveSummary(const Archive &archive,qint64 packed,int volumes) {
    int files=0,folders=0,encrypted=0;
    qint64 total=0;
    for(const auto &e:archive.entries){
        if(e.folder){++folders;continue;}
        ++files;
        if(e.encrypted)++encrypted;
        if(e.size<0 || total<0 || total>INT64_MAX-e.size)total=-1;
        else total+=e.size;
    }
    auto methods=archive.methods.values();methods.sort();
    return {{"format",archive.format},{"methods",Arr::fromStringList(methods)},
            {"files",files},{"folders",folders},{"encrypted",encrypted},{"size",total},
            {"packed",packed},{"volumes",volumes}};
}

Str revision(const Str &file) {
    SezStat s {};
    check(!sez_lstat(file.toUtf8(), &s) && S_ISREG(s.st_mode), "changed");
    return Str("%1:%2:%3:%4:%5")
        .arg(qulonglong(s.st_dev))
        .arg(qulonglong(s.st_ino))
        .arg(s.st_size)
        .arg(s.st_ctim.tv_sec)
        .arg(s.st_ctim.tv_nsec);
}
using Manifest = QMap<Str, QByteArray>;
const QByteArray directoryMark("dir");
void legalMember(const Str &name) {
    check(name.size() <= 4096 && name.count('/') < 128 && !name.contains('\\') && !name.contains('\r') &&
              !name.contains('\n') && !name.startsWith('@'),
          "path");
    for (const auto &part : name.split('/'))
        leaf(part);
}
void reserveNode(Manifest &items, const Str &name, const QByteArray &digest, bool existingDirectory = false) {
    legalMember(name);
    Str parent = name;
    while (parent.contains('/')) {
        parent.truncate(parent.lastIndexOf('/'));
        check(!items.contains(parent) || items[parent] == directoryMark, "occupied");
        items[parent] = directoryMark;
    }
    if (items.contains(name))
        check(existingDirectory && items[name] == directoryMark && digest == directoryMark, "occupied");
    items[name] = digest;
    check(items.size() <= 50000, "limit");
}
Manifest inventory(Archive &a,const Str &password={}) {
    Manifest hashes, items;
    bool protectedData=false;
    for (const auto &e : a.entries) {
        check(!e.link && e.size >= 0,"readonly");
        if(password.isEmpty())check(!e.encrypted,"readonly");
        else if(!e.folder && e.size>0){
            check(e.encrypted,"encryption");protectedData=true;
        }
        legalMember(e.path);
    }
    if(!password.isEmpty())check(protectedData,"encryption");
    a.unpack(password, {}, {}, maxBytes, 50000, nullptr, &hashes);
    for (const auto &e : a.entries) {
        check(e.folder || hashes.contains(e.path), "size");
        reserveNode(items, e.path, e.folder ? directoryMark : hashes[e.path], true);
    }
    return items;
}
void ensureSpace(const Str &path, qint64 n) {
    check(n >= 0 && n <= QStorageInfo(path).bytesAvailable() - (64LL << 20), "limit");
}

static Str updateParent(const Str &file,const Obj &r){
    const auto parent=QFileInfo(file).absolutePath();
    if(!r.contains("workspace"))return parent;
    const auto path=r["workspace"].toString();
    const QFileInfo dir(path);SezStat info{};
    check(dir.absolutePath()==parent && dir.canonicalFilePath()==path &&
          dir.fileName().startsWith(".7zip-session-") && !sez_lstat(path.toUtf8(),&info) &&
          S_ISDIR(info.st_mode) && info.st_uid==sez_geteuid() && !(info.st_mode&0077),"readonly");
    return path;
}

// Enumerating a mirror source must fail closed: QDir::entryList() cannot
// distinguish an empty folder from some read errors. Reject unrepresentable names.
static List sourceNames(const Str &path){
    const int fd=::sez_open(path.toUtf8(),O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC|O_RDONLY);
    check(fd>=0,"path");
    DIR *raw=::sez_fdopendir(fd);
    if(!raw){::sez_close(fd);check(false,"path");}
    auto closeDir=[](DIR *d){::sez_closedir(d);};
    std::unique_ptr<DIR,decltype(closeDir)> handle(raw,closeDir);
    List result;
    for(;;){
        errno=0;auto *entry=::sez_readdir(raw);
        if(!entry){check(errno==0,"path");break;}
        const QByteArray bytes(entry->d_name);
        if(bytes=="."||bytes=="..")continue;
        const auto name=Str::fromUtf8(bytes);
        check(name.toUtf8()==bytes,"path");check(result.size()<50000,"limit");
        result.append(name);
    }
    return result;
}

// Internal modes are C++ call-site capabilities, never JSON options. The
// coordinator may only bypass the publication handshake for a private copy.
Obj changeArchive(const Str &file,const Obj &r,bool internal=false,bool child=false,QMap<Str,Stamp> *sourceDirs=nullptr,bool joinedSet=false,bool nestedLayer=false) {
    check(!joinedSet||(internal&&!child&&sourceDirs),"readonly");
    const QFileInfo original(file);
    const Str type = original.suffix().toLower();
    const Str pw=r["password"].toString();
    const Str action=r["action"].toString();
    const bool rekey=action=="rekey";
    const Str nextPw=rekey?r["newPassword"].toString():pw;
    check((action=="replace-child")==child,"readonly");
    check(!r.contains("internal") && !r.contains("child"),"readonly");
    check(!r.contains("replacement")||child,"readonly");
    check(!r.contains("newPassword")||rekey,"readonly");
    if(rekey)check(!pw.isEmpty()&&!nextPw.isEmpty()&&nextPw!=pw&&!nextPw.contains('\r')&&
                   !nextPw.contains('\n')&&!nextPw.contains(QChar(0))&&nextPw.toUtf8().size()<=1024,"password");
    // A password belongs to a user update, a joined set rewrap or one of the
    // private nested layers of changeNested. nestedLayer is a call-site
    // capability: it is never read from the request.
    check((pw.isEmpty()&&!r["protected"].toBool())||
          (!pw.isEmpty()&&r["protected"].toBool()&&(!child||nestedLayer)&&(!internal||joinedSet||nestedLayer)),
          "readonly");
    check((type == "7z" || type == "zip" || (internal&&type=="tar")) && original.canonicalFilePath() == file && remember(file),
          "readonly");
    check(!r["revision"].toString().isEmpty() && revision(file) == r["revision"].toString(), "changed");
    const auto st = inputs.value(file).value;
    check(st.st_nlink == 1 && st.st_uid == sez_geteuid() && !(st.st_mode & 07000) && st.st_size <= maxBytes,
          "readonly");
    QFile lock;
    const int fd = ::sez_open(file.toUtf8(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    check(fd >= 0 && lock.open(fd, QIODevice::ReadWrite, QFileDevice::AutoCloseHandle), "readonly");
    check(!sez_flock(fd, LOCK_EX | LOCK_NB), "changed");
    verifyInputs();
    QByteArray attrs(65536, 0);
    // POSIX xattr/ACL inspection is not applied on Windows: sez_flistxattr() reports
    // no attributes there, so the loop below stays empty and the Linux path is unchanged.
    auto n = sez_flistxattr(fd, attrs.data(), attrs.size());
    check(n >= 0, "readonly");
    for (auto key : attrs.left(int(n)).split('\0'))
        check(key.isEmpty() || key == "security.selinux",
              "readonly"); // never silently drop ACLs or user metadata
    auto magic = lock.peek(8);
    check(type=="tar" || (type == "7z" ? magic.startsWith(QByteArray::fromHex("377abcaf271c"))
                       : (magic.startsWith("PK\003\004") || magic.startsWith("PK\005\006"))),
          "readonly");
    const auto parentPath=updateParent(file,r);
    MarkedDir tmp(parentPath + "/.7zip-change-XXXXXX");
    check(tmp.isValid(), "readonly");
    const Str copy = tmp.filePath("update." + type), base = tmp.filePath("data");
    check(QDir().mkdir(base));
    ensureSpace(base, st.st_size * 2);
    {
        QFile dst(copy);
        check(dst.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        qint64 left = st.st_size;
        pump(lock, dst, left);
        check(left == 0 && dst.flush(), "changed");
    }
    verifyInputs();
    Manifest expected;
    QSet<Str> explicitDirs;
    const Str mode=r.value("mode").toString("strict");
    const bool merge=mode!="strict";
    QMap<Str,qint64> times;
    QMap<Str,Stamp> dirs;
    int added=0,replaced=0,removed=0,skipped=0;
    List removedSample;
    const auto checkDirs=[&]{for(auto it=dirs.cbegin();it!=dirs.cend();++it)check(it.value().matches(it.key()),"changed");};
    {
        Archive before;
        before.open(copy,pw,50000,type=="tar");
        check(before.format.compare(type,Qt::CaseInsensitive)==0,"format");
        for (const auto &entry : before.entries)
            if (entry.folder)
                explicitDirs.insert(entry.path);
        if(merge)for(const auto &e:before.entries)times.insert(e.path,e.mtime);
        expected=inventory(before,pw);
        if(rekey){
            // Re-encrypt from scratch in the private workspace. An in-place
            // password option on 7zz would leave unchanged members under the old key.
            qint64 total=0;
            for(const auto &e:before.entries){
                check(e.size<=maxBytes-total,"limit");total+=e.size;
                check(!e.path.contains(QChar(0)),"path");
            }
            ensureSpace(base,total*2+st.st_size);
            before.unpack(pw,base,{},maxBytes,50000);
            for(const auto &e:before.entries){
                if(e.folder||!e.mtime)continue;
                QFile item(base+"/"+e.path);
                check(item.open(QIODevice::ReadWrite) && item.setFileTime(QDateTime::fromSecsSinceEpoch(e.mtime),QFileDevice::FileModificationTime));
            }
        }
    }
    Str op = r["action"].toString(), name = r["name"].toString(), prefix = r["prefix"].toString();
    List members = strings(r["members"]), args;
    if (!prefix.isEmpty())
        check(prefix.endsWith('/') && expected.value(prefix.chopped(1)) == directoryMark, "path");
    for (auto member : members)
        check(expected.contains(member), "changed");
    if (op == "rename" || op == "edit")
        check(members.size() == 1, "single");
    if (op == "rename" || op == "create" || op == "mkdir")
        leaf(name);
    const auto below = [](const Str &key, const Str &parent) {
        return key == parent || key.startsWith(parent + "/");
    };
    List files;
    if(rekey){
        check(QFile::remove(copy));
        args=List{"a","-snl"};files=children(base);
        check(!files.isEmpty(),"encryption");
    }else if(child){
        check(members.size()==1&&expected.value(members.first())!=directoryMark,"single");
        const auto member=members.first();
        const Str src=r["replacement"].toString();
        check(!src.isEmpty() && !src.contains(QChar(0)) && QFileInfo(src).canonicalFilePath()==src && src!=file,"path");
        SezStat item{};
        check(!sez_lstat(src.toUtf8(),&item)&&S_ISREG(item.st_mode)&&item.st_uid==sez_geteuid()&&item.st_nlink==1&&
              item.st_size>0 && item.st_size<=maxBytes && remember(src),"special");
        ensureSpace(base,item.st_size);
        QFile input,output(base+"/"+member);
        check(QDir().mkpath(QFileInfo(output.fileName()).absolutePath()));
        int fd=::sez_open(src.toUtf8(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
        check(fd>=0&&input.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle),"path");
        check(output.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        qint64 left=item.st_size;QCryptographicHash digest(QCryptographicHash::Sha256);
        while(left){
            auto chunk=input.read(qMin(left,262144LL));
            check(!chunk.isEmpty()&&output.write(chunk)==chunk.size());digest.addData(chunk);left-=chunk.size();
        }
        check(output.flush());output.close();expected[member]=digest.result();
        files=children(base);args=List{"a","-snl","-up1q1r2x2y2z2w2"};
    }else if (op == "rename" || op == "delete") {
        check(!members.isEmpty(), "single");
        QSet<Str> selected(members.begin(), members.end());
        Str old = members.first(), target = old.left(old.lastIndexOf('/') + 1) + name;
        if (op == "rename") {
            legalMember(target);
            check(!expected.contains(target), "occupied");
            args = List{"rn"};
            files = List{old, target};
        } else {
            args = List{"d"};
            files = members;
        }
        Manifest after;
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            Str key = it.key();
            if (it.value() == directoryMark && !explicitDirs.contains(key))
                continue;
            Str parent = key;
            while (!selected.contains(parent) && parent.contains('/'))
                parent.truncate(parent.lastIndexOf('/'));
            if (selected.contains(parent)) {
                if (op == "delete")
                    continue;
                key = target + key.mid(old.size());
            }
            reserveNode(after, key, it.value(), true);
        }
        expected = after;
    } else if (op == "mkdir" || op == "create" || op == "edit" || op == "add") {
        args = List{"a", "-snl", "-up1q1r2x2y2z2w2"};
        if (op == "add") {
            List sources = strings(r["sources"]);
            check(!sources.isEmpty() && sources.size() <= 4096, "limit");
            qint64 remaining = maxBytes;
            QSet<Str> seen;
            const Str scope=prefix+bn(sources.first());
            if(mode=="sync")check(sources.size()==1 && QFileInfo(sources.first()).isDir() &&
                                  expected.value(scope)==directoryMark,"single");
            std::function<void(Str, Str)> stageSource = [&](Str src, Str key) {
                legalMember(key);
                check(!seen.contains(key),"occupied");seen.insert(key);check(seen.size()<=50000,"limit");
                const bool present=expected.contains(key);
                check(!present||merge,"occupied");
                SezStat stat {};
                check(!::sez_lstat(src.toUtf8(), &stat), "path");
                check(src != file && src != tmp.path() && (S_ISDIR(stat.st_mode) || S_ISREG(stat.st_mode)),
                      "special");
                check(!present || (S_ISDIR(stat.st_mode)==(expected.value(key)==directoryMark)),"occupied");
                if (S_ISDIR(stat.st_mode)) {
                    check(src!="/"&&!below(file, src) && ::sez_access(src.toUtf8(), R_OK | X_OK) == 0, "path");
                    dirs[src] = Stamp{stat};
                    if(!present)++added;
                    reserveNode(expected,key,directoryMark,true);
                    check(QDir().mkpath(base + "/" + key));
                    for (const auto &child : sourceNames(src))
                        stageSource(src + "/" + child, key + "/" + child);
                    return;
                }
                check(remember(src),"changed");
                if(present && mode=="newer" && qint64(stat.st_mtim.tv_sec)<=times.value(key)){
                    ++skipped;return;
                }
                check(stat.st_size>=0 && stat.st_size<=remaining,"limit");
                ensureSpace(base, stat.st_size);
                remaining -= stat.st_size;
                QFile in, out(base + "/" + key);
                check(QDir().mkpath(QFileInfo(out.fileName()).absolutePath()));
                int input = ::sez_open(src.toUtf8(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
                check(input >= 0 && in.open(input, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle),
                      "path");
                check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly));
                QCryptographicHash sha(QCryptographicHash::Sha256);
                qint64 size = stat.st_size;
                while (size) {
                    auto b = in.read(qMin(size, 262144LL));
                    check(!b.isEmpty() && out.write(b) == b.size());
                    sha.addData(b);
                    size -= b.size();
                }
                check(out.flush());
                out.setFileTime(QFileInfo(src).lastModified(), QFileDevice::FileModificationTime);
                if(present){++replaced;expected.remove(key);}else ++added;
                reserveNode(expected,key,sha.result());
            };
            for (auto src : sources) {
                check(!src.contains(QChar(0)) && QFileInfo(src).isAbsolute() &&
                          QFileInfo(src).canonicalFilePath() == src,
                      "path");
                Str key = prefix + bn(src);
                stageSource(src, key);
            }
            checkDirs();
            if(mode=="sync"){
                // Only exact descendants of the selected root may be removed.
                // The expected manifest independently checks the engine's selection.
                const auto under=scope+"/";
                List deletions;int argBytes=0;
                for(auto it=expected.begin();it!=expected.end();){
                    const Str key=it.key();
                    if(!key.startsWith(under)||seen.contains(key)){++it;continue;}
                    if(it.value()!=directoryMark||explicitDirs.contains(key)){
                        if(removedSample.size()<8)removedSample.append(key);
                        ++removed;
                    }
                    const auto parent=key.left(key.lastIndexOf('/'));
                    if(seen.contains(parent)){
                        argBytes+=key.toUtf8().size()+1;
                        check(argBytes<=524288&&deletions.size()<8192,"limit");
                        deletions.append(key);
                    }
                    it=expected.erase(it);
                }
                if(!deletions.isEmpty()){
                    verifyInputs();
                    run(List{"d","-ssc","-spd","-bso0","-bsp0","-t"+type,"--",copy}+deletions,{},base);
                }
            }
            if(merge && !added && !replaced && !removed)check(false,"unchanged");
        } else {
            const Str key = op == "edit" ? members.first() : prefix + name;
            if (op == "edit") {
                check(expected[key] != directoryMark && r["body"].isString(), "single");
                expected.remove(key);
            }
            legalMember(key);
            auto encoded = r["body"].toString().toLatin1();
            auto bytes = QByteArray::fromBase64(encoded);
            check(bytes.size() <= (r["external"].toBool() ? (4 << 20) : (1 << 20)) && bytes.toBase64() == encoded, "limit");
            if (op != "edit")
                check(bytes.isEmpty(), "path");
            const bool folder = op == "mkdir";
            reserveNode(expected, key,
                        folder ? directoryMark : QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
            QFile out(base + "/" + key);
            check(QDir().mkpath(folder ? out.fileName() : QFileInfo(out.fileName()).absolutePath()));
            if (!folder)
                check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly) &&
                      out.write(bytes) == bytes.size() && out.flush());
        }
        // 7zz strips leading directories from ./dir/file. Supply only staged roots.
        files = children(base);
    } else
        check(false, "format");
    verifyInputs();
    ensureSpace(base, st.st_size);
    if(!nextPw.isEmpty()){
        args<<"-p";
        if(type=="7z")args<<"-mhe=on";
        else if(args.first()=="a")args<<"-mem=AES256";
    }
    run(args + List{"-ssc", "-spd", "-bso0", "-bsp0", "-t" + type, "--", copy} + files,nextPw,base,-1,!rekey&&type=="7z");
    Archive after;
    after.open(copy,nextPw,50000,type=="tar");
    check(after.format.compare(type,Qt::CaseInsensitive)==0,"format");
    check(inventory(after,nextPw)==expected,"verify");
    if(!nextPw.isEmpty()&&type=="7z"){
        bool locked=false;
        passwordRequested=false;
        try{Archive plain;plain.open(copy,{},50000);}
        catch(const char *why){if(qstrcmp(why,"password"))throw;locked=passwordRequested;}
        passwordRequested=false;check(locked,"encryption");
    }
    auto items = archiveItems(after);
    QFile result(copy);
    check(result.open(QIODevice::ReadWrite) && !sez_fchown(result.handle(), st.st_uid, st.st_gid) &&
          !sez_fchmod(result.handle(), st.st_mode & 0777) && !sez_fsync(result.handle()));
    const qint64 resultSize = result.size();
    const auto checkedCopy=revision(copy);
    if(!internal){
        Obj notice{{"ready",true}};
        if(merge){
            notice["added"]=added;notice["replaced"]=replaced;notice["removed"]=removed;
            notice["skipped"]=skipped;notice["sample"]=Arr::fromStringList(removedSample);
        }
        send(notice);
        check(receive()["commit"].toBool(),"cancel");
    }
    verifyInputs();checkDirs();
    if(sourceDirs)*sourceDirs=dirs;
    check(inputs.value(file).matches(file) && revision(copy)==checkedCopy,"changed");
#ifdef _WIN32
    // Windows cannot rename a file over one that still has an open handle.
    result.close();
    after.close();
    lock.close();
#endif
    check(!::sez_rename(copy.toUtf8(), file.toUtf8()), "io");
    if(internal)inputs.remove(file);
    const int parent = ::sez_open(original.absolutePath().toUtf8(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent >= 0) {
        sez_fsync(parent);
        sez_close(parent);
    }
    return {{"items", items}, {"revision", revision(file)}, {"summary",archiveSummary(after,resultSize,1)}};
}
