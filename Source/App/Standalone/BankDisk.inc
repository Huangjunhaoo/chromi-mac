// Main-thread persistence only. nil plus absent distinguishes a missing
// file from a damaged, oversized or unreadable bank. Never read past the cap.
-(NSData*)readBankFile:(NSURL*)url absent:(bool*)absent{
    *absent=false;
    const int fd=::open(url.fileSystemRepresentation,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0){*absent=errno==ENOENT;return nil;}
    struct ReaderFD{int fd;~ReaderFD(){::close(fd);}} reader{fd};
    struct stat info{};
    if(::fstat(fd,&info)!=0||!S_ISREG(info.st_mode)||info.st_size<16||
       info.st_size>off_t(chroma::Bank::maxNamedSize))return nil;
    auto data=[NSMutableData dataWithLength:NSUInteger(info.st_size)];
    auto dst=static_cast<unsigned char*>(data.mutableBytes);
    for(NSUInteger done=0;done<data.length;){
        const ssize_t n=::read(fd,dst+done,data.length-done);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)return nil;
        done+=NSUInteger(n);
    }
    unsigned char extra=0;
    ssize_t n;
    do{n=::read(fd,&extra,1);}while(n<0&&errno==EINTR);
    return n==0?data:nil;
}
// The file and lock are the same ones used by Chromi AU 1.7.1.
-(BOOL)bankResult:(SharedPresets::Result)r target:(int)target{
    using T=SharedPresets;
    switch(r){
        case T::None:return YES;
        case T::Updated:lockedBank=false;self.needsDisplay=YES;return YES;
        case T::Stored:case T::Renamed:{
            lockedBank=false;
            NSString* title=r==T::Stored?@"已保存":@"已更新全局预设名";
            [self status:[NSString stringWithFormat:@"%@  %@",title,[self labelForSlot:target]]];
            return YES;
        }
        case T::Recording:[self status:@"请先结束手势录制，本次未保存"];break;
        case T::Displaced:[self status:@"已切换音色，本次未保存"];break;
        case T::Conflict:
            [self status:@"该编号已在其他窗口更新，本次未覆盖。请核对预设后重试。"];
            nextLibraryCheck=0;break;
        case T::Unavailable:
            lockedBank=true;
            [self status:@"全局预设库不可用，已保留原文件，未写入更改。"];break;
        case T::Busy:[self status:@"预设库正忙，请稍后重试"];break;
    }
    return NO;
}
-(void)finishBank{
    if(!library.busy())return;
    const int target=library.destination();
    const bool saving=library.saving();
    auto result=library.pump(rack,running,programNames,testMode);
    pendingSave=library.saving();
    if(result!=SharedPresets::None){
        const bool ok=[self bankResult:result target:target];
        if(saving)writeFailed=!ok;
    }
}
-(void)refreshLibrary:(BOOL)force{
    if(testMode||editing||library.busy())return;
    if(!force&&!lockedBank&&!library.changed())return;
    bool recovered=lockedBank;
    auto result=library.refresh(rack,running);
    if(result==SharedPresets::Unavailable){
        if(!lockedBank)[self bankResult:result target:-1];
        return;
    }
    lockedBank=false;
    if(recovered)[self status:@"全局预设库已恢复"];
    [self finishBank];
}
-(void)loadBank{
    if(testMode)return;
    NSURL* folder=[[NSURL fileURLWithPath:NSHomeDirectory() isDirectory:YES]
                     URLByAppendingPathComponent:@"Library/Application Support/Chroma Study" isDirectory:YES];
    bool legacyFailed=false;
    for(NSString* name in @[@"Programs-1.6.2.ccbk",@"Programs-1.6.1.ccbk",@"Programs-1.6.ccbk",@"Programs-1.5.ccbk",
                            @"Programs-1.4.ccbk",@"Programs-1.3.ccbk",@"Programs-1.2.ccbk",
                            @"Programs-1.1.ccbk",@"Programs.ccbk"]){
        bool absent=false;
        NSData* d=[self readBankFile:[folder URLByAppendingPathComponent:name] absent:&absent];
        if(absent)continue;
        if(d){
            const auto* p=static_cast<const std::uint8_t*>(d.bytes);
            legacyFailed=!library.migrate({p,p+d.length},rack.sampleRate());
        }else legacyFailed=true;
        break;
    }
    [self refreshLibrary:YES];
    if(legacyFailed&&!lockedBank)[self status:@"旧版预设未导入，原文件已保留。当前使用全局预设库。"];
}
