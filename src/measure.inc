// Included inside fs7. Stream regular files into the bundled engine's hash API.
// The requested label and the engine name are deliberately different for SHA3.
Obj batchHash(const List &paths,const Str &label){
    check(paths.size()<=1024,"limit");
    const Str key=label=="SHA3-256"?label:Str(label).remove('-');
    check(List{"CRC32","CRC64","MD5","SHA1","SHA256","SHA384","SHA512","SHA3-256","XXH64","BLAKE2sp"}.contains(key),"format");
    CMyComPtr<IHashers> registry;
    check(GetHashers(&registry)==S_OK && registry,"backend");
    CMyComPtr<IHasher> hasher;
    for(UInt32 i=0;i<registry->GetNumHashers();++i){
        Prop prop;
        if(registry->GetHasherProp(i,NMethodPropID::kName,&prop)!=S_OK || prop.text()!=key)continue;
        check(registry->CreateHasher(i,&hasher)==S_OK,"backend");break;
    }
    check(hasher && hasher->GetDigestSize()>0 && hasher->GetDigestSize()<=64,"backend");
    qint64 total=0,done=0;
    for(const auto &path:paths){
        check(remember(path),"path");
        const auto size=inputs.value(path).value.st_size;
        check(size>=0 && size<=INT64_MAX-total,"limit");total+=size;
    }
    Meter meter{total};Arr rows;
    QByteArray buffer(256<<10,0);
    for(const auto &path:paths){
        const auto expected=inputs.value(path).value;
        int fd=::sez_open(path.toUtf8(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
        check(fd>=0,"path");QFile in;
        if(!in.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){::sez_close(fd);check(false);}
        SezStat st{};
        check(!::sez_fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_ino==expected.st_ino&&st.st_dev==expected.st_dev,"changed");
        hasher->Init();qint64 left=expected.st_size;
        while(left>0){
            const auto n=in.read(buffer.data(),qMin<qint64>(buffer.size(),left));
            check(n>0,"changed");hasher->Update(buffer.constData(),UInt32(n));
            left-=n;done+=n;meter.update(done);
        }
        QByteArray digest(int(hasher->GetDigestSize()),0);
        hasher->Final(reinterpret_cast<Byte*>(digest.data()));
        if(digest.size()<=8)std::reverse(digest.begin(),digest.end());
        rows.append(Obj{{"path",path},{"size",qint64(expected.st_size)},
                        {"digest",Str::fromLatin1(digest.toHex().toUpper())}});
    }
    verifyInputs();
    return {{"algorithm",label},{"digests",rows}};
}

Obj measureCpu(const Obj &request){
    const auto cpus=qBound(1,QThread::idealThreadCount(),32);
    const int threads=request.contains("threads")?request["threads"].toInt(-1):qMin(cpus,4);
    const int log=request.contains("dictLog")?request["dictLog"].toInt(-1):20;
    check(log>=18 && log<=25 && threads>=1 && threads<=cpus,"format");
    // Reject excessively large benchmark combinations before launching the engine.
    const auto planned=(qint64(1)<<log)*10*((threads+1)/2)+qint64(threads)*(16<<20);
    check(planned<=(2LL<<30),"limit");
    const Str raw=Str::fromUtf8(run({"b","1",Str("-mmt%1").arg(threads),Str("-md%1").arg(log),"-bsp0"}));
    check(raw.size()<65536,"limit");
    const QRegularExpression row(R"(^\s*(\d+):\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*\|\s*(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*$)");
    const QRegularExpression total(R"(^\s*Tot:\s+(\d+)\s+(\d+)\s+(\d+)\s*$)");
    const QRegularExpression memory(R"(RAM usage:\s+(\d+)\s+MB.*Benchmark threads:\s+(\d+))");
    Arr rows;int usage=0,rating=0,ram=0,actual=0;
    for(const auto &line:raw.split('\n')){
        auto m=row.match(line);
        if(m.hasMatch()){
            auto values=[&](int i){Arr a;for(int j=0;j<4;++j)a.append(m.captured(i+j).toInt());return a;};
            rows.append(Obj{{"log",m.captured(1).toInt()},{"compress",values(2)},{"decompress",values(6)}});
        }
        m=total.match(line);
        if(m.hasMatch()){usage=m.captured(1).toInt();rating=m.captured(3).toInt();}
        m=memory.match(line);
        if(m.hasMatch()){ram=m.captured(1).toInt();actual=m.captured(2).toInt();}
    }
    check(actual==threads && ram>0 && rating>0 && usage>0 && !rows.isEmpty() &&
          rows.last().toObject()["log"].toInt()==log,"backend");
    return {{"text",raw},{"rows",rows},{"threads",actual},{"memoryMiB",ram},{"mips",rating},{"usage",usage}};
}
