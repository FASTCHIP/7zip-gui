// Byte-split 7z/ZIP only. A volume revision is a snapshot of the entire
// ordered sequence, not merely the first inode. Plain split files use parts().
static bool numberedArchive(const Str &first){
    return first.endsWith(".7z.001",Qt::CaseInsensitive)||first.endsWith(".zip.001",Qt::CaseInsensitive);
}
// No replace or auto-rename policy can safely mix a new loose set with an old tail.
static void freeVolumeNames(const Str &dest,const Str &stem){
    leaf(stem);
    const auto prefix=stem.toUtf8()+'.';
    auto *dir=::sez_opendir(dest.toUtf8());check(dir!=nullptr,"path");
    auto closeDir=[](DIR *d){::sez_closedir(d);};
    std::unique_ptr<DIR,decltype(closeDir)> handle(dir,closeDir);
    for(;;){
        check(true);errno=0;auto *entry=::sez_readdir(dir);
        if(!entry){check(errno==0,"path");break;}
        const QByteArray name(entry->d_name);
        if(!name.startsWith(prefix)||name.size()<prefix.size()+3)continue;
        auto digits=name.mid(prefix.size());
        check(!std::all_of(digits.cbegin(),digits.cend(),[](char c){return c>='0'&&c<='9';}),"occupied");
    }
}
struct NumberedSet {
    List files;
    Str token;
    qint64 total=0,unit=0;
    static Str suffix(int i){return Str(".%1").arg(i,3,10,QChar('0'));}
    static NumberedSet scan(const Str &first,bool rememberFiles){
        NumberedSet result;
        const QFileInfo info(first);const Str stem=info.fileName().chopped(4);
        leaf(stem);
        const Str prefix=stem+".";
        QMap<int,Str> paths;
        QDirIterator entries(info.absolutePath(),QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot);
        static const QRegularExpression number("^[0-9]{3,}\\z");
        while(entries.hasNext()){
            check(true);entries.next();const auto name=entries.fileName();
            if(!name.startsWith(prefix))continue;
            const auto part=name.mid(prefix.size());
            if(!number.match(part).hasMatch())continue;
            const int index=part.toInt();
            check(index>=1 && index<=50000 && name==stem+suffix(index) && !paths.contains(index),"sequence");
            paths.insert(index,entries.filePath());
        }
        check(!paths.isEmpty()&&paths.lastKey()==paths.size()&&paths.first()==first,"sequence");
        QCryptographicHash sha(QCryptographicHash::Sha256);
        sha.addData(stem.toUtf8());sha.addData("\0",1);
        for(const auto &path:paths){
            SezStat st{};
            check(!::sez_lstat(path.toUtf8(),&st)&&S_ISREG(st.st_mode),"path");
            if(rememberFiles)check(remember(path),"changed");
            if(!result.unit)result.unit=st.st_size;
            check(st.st_size>0,"sequence");check(st.st_size<=INT64_MAX-result.total,"limit");
            result.total+=st.st_size;
            result.files.append(path);
            sha.addData(revision(path).toUtf8());sha.addData("\n",1);
        }
        result.token="set1:"+Str::fromLatin1(sha.result().toHex());
        return result;
    }
    void unchanged() const {
        verifyInputs();
        check(scan(files.first(),false).token==token,"changed");
    }
    void join(const Str &joined,qint64 available) const {
        check(total<=available,"limit");
        QFile out(joined);check(out.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        Meter meter{total};
        for(const auto &path:files){
            const auto &snapshot=inputs.value(path);
            const int fd=::sez_open(path.toUtf8(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
            check(fd>=0,"changed");QFile in;
            if(!in.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){::sez_close(fd);check(false,"path");}
            SezStat st{};
            check(!::sez_fstat(fd,&st)&&S_ISREG(st.st_mode)&&snapshot.value.st_ino==st.st_ino&&
                  snapshot.value.st_dev==st.st_dev&&snapshot.value.st_size==st.st_size,"changed");
            qint64 left=st.st_size;
            while(left>0){
                const auto block=in.read(qMin(left,262144LL));check(!block.isEmpty(),"changed");
                check(out.write(block)==block.size());left-=block.size();meter.update(out.pos());
            }
        }
        check(out.pos()==total&&out.flush());out.close();unchanged();
    }
    void verifyContainer(const Archive &archive) const {
        const auto format=QFileInfo(files.first().chopped(4)).suffix();
        check(!archive.format.compare(format,Qt::CaseInsensitive),"format");
        Prop physical,offset;
        check(archive.a->GetArchiveProperty(kpidPhySize,&physical)==S_OK && physical.vt==VT_UI8 &&
              physical.uhVal.QuadPart==quint64(total),"sequence");
        check(archive.a->GetArchiveProperty(kpidOffset,&offset)==S_OK &&
              (offset.vt==VT_EMPTY || (offset.vt==VT_UI8&&offset.uhVal.QuadPart==0) ||
               (offset.vt==VT_I8&&offset.hVal.QuadPart==0)),"sequence");
    }
};
static QByteArray volumeDigest(const List &paths){
    QCryptographicHash sha(QCryptographicHash::Sha256);
    qint64 left=maxBytes;
    for(const auto &path:paths){
        QFile f;const auto fd=::sez_open(path.toUtf8(),O_NOFOLLOW|O_NONBLOCK|O_RDONLY|O_CLOEXEC);
        check(fd>=0,"changed");
        if(!f.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){::sez_close(fd);check(false,"io");}
        SezStat st{};check(!::sez_fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink==1&&st.st_size>0,"verify");
        for(qint64 n=st.st_size;n>0;){
            auto bytes=f.read(qMin(n,262144LL));check(!bytes.isEmpty(),"changed");
            n-=bytes.size();left-=bytes.size();check(left>=0,"limit");sha.addData(bytes);
        }
        check(::sez_fsync(fd)==0,"io");
    }
    return sha.result();
}

// A loose set cannot be swapped atomically part-by-part. Never replace any
// source: prepare a new directory, validate it, and publish by one no-replace move.
Obj changeVolumeSet(const Str &first,const Obj &r){
    const Str action=r.value("action").toString();
    check(List{"edit","mkdir","create","delete","rename","add","revolume","rekey"}.contains(action)&&
          r.value("chain").toArray().isEmpty()&&!r.value("outer").toBool()&&
          !r.contains("mode")&&!r.value("external").toBool(),"readonly");
    const Str pw=r.value("password").toString();
    check((!r.contains("password")&&!r.value("protected").toBool())||
          (!pw.isEmpty()&&r.value("protected").toBool()),"readonly");
    check((action=="rekey")==r.contains("newPassword"),"readonly");
    const auto src=NumberedSet::scan(first,true);
    const auto info=QFileInfo(first);
    check(info.canonicalFilePath()==first,"readonly");
    check(src.token==r.value("revision").toString(),"changed");
    const auto folder=r.value("setFolder").toString();leaf(folder);
    check(folder.toUtf8().size()<=255&&!folder.startsWith('.')&&!folder.contains('\\')&&
          !folder.contains('\r')&&!folder.contains('\n')&&folder==folder.trimmed(),"path");
    static const QRegularExpression looksLikeVolume(R"(\.(7z|zip)\.[0-9]{3,}$)",QRegularExpression::CaseInsensitiveOption);
    check(!looksLikeVolume.match(folder).hasMatch(),"path");
    const auto parent=info.absolutePath();const auto dest=QDir(parent).filePath(folder);
    check(!exists(dest),"occupied");
    const auto base=updateParent(first,r);
    const auto mib=r.contains("volumeMiB")?r.value("volumeMiB").toInt(-1):0;
    check(mib>=0&&mib<=1048576,"format");
    const qint64 unit=mib?(qint64(mib)<<20):src.unit;
    const auto limit=r.contains("limit")?r.value("limit").toDouble(-1):double(maxBytes);
    check(limit>=1&&limit<=double(maxBytes)&&limit==double(qint64(limit))&&src.total<=qint64(limit),"limit");
    check(unit>0,"limit");
    if(action=="add")for(const auto &path:strings(r.value("sources"))){
        const auto real=QFileInfo(path).canonicalFilePath();
        check(!real.isEmpty()&&real!="/"&&!first.startsWith(real+"/")&&!src.files.contains(real),"special");
        if(r.contains("workspace"))check(real!=base&&!real.startsWith(base+"/"),"special");
    }
    SezStat parentStat{};
    check(!::sez_stat(parent.toUtf8(),&parentStat)&&S_ISDIR(parentStat.st_mode),"path");
    ensureSpace(base,src.total*2);
    MarkedDir tmp(base+"/.7zip-volumes-XXXXXX");
    check(tmp.isValid()&&QFileInfo(tmp.path()).canonicalFilePath()==tmp.path(),"readonly");
    const auto stem=bn(first.chopped(4));const auto joined=tmp.filePath(stem);
    src.join(joined,qint64(limit));
    Obj result;
    {
        Archive before;before.open(joined,pw,50000);src.verifyContainer(before);
        for(const auto &entry:before.entries)check((!entry.encrypted||!pw.isEmpty())&&!entry.link,"readonly");
        if(action=="revolume"){
            inventory(before,pw); // CRC, names, size ceilings and unsafe entries
            result["items"]=archiveItems(before);
            result["summary"]=archiveSummary(before,src.total,1);
        }
    }
    QMap<Str,Stamp> sourceDirs;
    if(action!="revolume"){
        Obj inner=r;inner.remove("workspace");inner.remove("setFolder");inner.remove("volumeMiB");
        inner["paths"]=Arr{joined};inner["revision"]=revision(joined);
        result=changeArchive(joined,inner,true,false,&sourceDirs,true);
    }
    src.unchanged();
    const auto size=QFileInfo(joined).size();
    check(size>0&&size<=qint64(limit)&&(size-1)/unit<50000,"limit");
    const Str ready=tmp.filePath("ready"),staging=tmp.filePath("split");
    check(QDir().mkdir(ready)&&QDir().mkdir(staging));
    parts(joined,ready,staging,unit,false);
    const auto newSet=NumberedSet::scan(ready+"/"+bn(first),false);
    const auto verifyOutput=[&]{
        check(sourceNames(ready).size()==newSet.files.size(),"changed");
        newSet.unchanged();
    };
    check(newSet.total==size&&newSet.unit==qMin(size,unit)&&newSet.files.size()==1+(size-1)/unit,"verify");
    check(volumeDigest(List{joined})==volumeDigest(newSet.files),"verify");
    SezStat readyStat{};check(!::sez_lstat(ready.toUtf8(),&readyStat)&&S_ISDIR(readyStat.st_mode),"changed");
    const auto syncDirectory=[](const Str &path){
        const int fd=::sez_open(path.toUtf8(),O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW|O_RDONLY);
        if(fd<0)return false;
        const bool ok=::sez_fsync(fd)==0;::sez_close(fd);return ok;
    };
    check(syncDirectory(ready));verifyOutput();src.unchanged();
    const auto output=dest+"/"+bn(first);
    auto summary=result["summary"].toObject();summary["volumes"]=newSet.files.size();
    summary["volumeBytes"]=newSet.unit;summary["packed"]=newSet.total;
    result["summary"]=summary;result["revision"]=newSet.token;result["output"]=output;
    send({{"ready",true},{"output",output},{"volumes",newSet.files.size()}});
    check(receive().value("commit").toBool(),"cancel");
    SezStat now{};
    check(!::sez_stat(parent.toUtf8(),&now)&&parentStat.st_dev==now.st_dev&&parentStat.st_ino==now.st_ino,"changed");
    check(!::sez_lstat(ready.toUtf8(),&now)&&S_ISDIR(now.st_mode)&&now.st_dev==readyStat.st_dev&&
          now.st_ino==readyStat.st_ino&&now.st_uid==sez_geteuid()&&!(now.st_mode&0077),"changed");
    for(auto it=sourceDirs.cbegin();it!=sourceDirs.cend();++it)check(it.value().matches(it.key()),"changed");
    verifyOutput();src.unchanged();
    if(::sez_renameat2(AT_FDCWD,ready.toUtf8(),AT_FDCWD,dest.toUtf8(),RENAME_NOREPLACE))
        throw (errno==EEXIST||errno==ENOTEMPTY)?"occupied":"io";
    syncDirectory(parent);
    return result;
}
