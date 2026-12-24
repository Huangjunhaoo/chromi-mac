// Names belong to the main thread. Only numeric events cross the real-time queue.
// A rename never re-stores the live patch, reloads a slot or touches Gesture.
-(NSString*)nameForSlot:(int)target{
    return target>=0&&target<chroma::programCount?str(programNames[target]):@"";
}
-(NSString*)labelForSlot:(int)target{
    if(target<0||target>=chroma::programCount)return slot(target);
    NSString* name=[self nameForSlot:target];
    if(!name.length)name=rack.view.exists(target)?@"未命名":@"空";
    return [NSString stringWithFormat:@"%@  %@",slot(target),name];
}
-(BOOL)canEditSlot:(int)target renameOnly:(BOOL)renameOnly{
    if(lockedBank){[self status:@"预设库读取失败，已暂停保存和改名"];return NO;}
    if(library.busy()){[self status:@"正在同步预设，请稍候"];return NO;}
    if(target<0||target>=chroma::programCount||(renameOnly&&!rack.view.exists(target))){
        [self status:@"请先保存音色，或选择一个已存的预设再改名"];return NO;
    }
    return YES;
}
-(NSString*)cleanName:(NSString*)raw{
    if(!raw)return nil;
    NSString* name=[raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if(![name canBeConvertedToEncoding:NSUTF8StringEncoding]||
       [name lengthOfBytesUsingEncoding:NSUTF8StringEncoding]>chroma::Bank::maxNameBytes){
        [self status:@"名称太长，请缩短后重试"];return nil;
    }
    for(NSUInteger i=0;i<name.length;i++){
        unichar c=[name characterAtIndex:i];
        if(c<32||(c>=127&&c<=159)||c==0x2028||c==0x2029){
            [self status:@"请使用单行名称"];return nil;
        }
    }
    return name;
}
-(BOOL)renameSlot:(int)target name:(NSString*)raw{
    if(![self canEditSlot:target renameOnly:YES])return NO;
    NSString* name=[self cleanName:raw];
    if(!name)return NO;
    auto result=library.rename(rack,running,target,name.UTF8String,testMode);
    if(![self bankResult:result target:target])return NO;
    pendingDetail=nil;pendingSave=library.saving();
    [self finishBank];self.needsDisplay=YES;
    return YES;
}
-(BOOL)saveSlot:(int)target name:(NSString*)raw revision:(unsigned)revision{
    if(![self canEditSlot:target renameOnly:NO])return NO;
    NSString* name=[self cleanName:raw];
    if(!name)return NO;
    if(rack.view.gesture==2){[self status:@"请先结束手势录制，再保存预设"];return NO;}
    if(rack.view.recallRevision!=revision){[self status:@"已切换音色，本次未保存"];return NO;}
    auto result=library.capture(rack,running,target,name.UTF8String,revision);
    if(![self bankResult:result target:target])return NO;
    pendingDetail=nil;pendingSave=true;
    if(!running)[self checkMessages];
    self.needsDisplay=YES;
    return YES;
}
-(NSAlert*)nameDialog:(int)target renameOnly:(BOOL)renameOnly{
    const bool overwrite=!renameOnly&&rack.view.exists(target);
    NSAlert* a=[NSAlert new];
    a.messageText=[NSString stringWithFormat:renameOnly?@"给 %@ 改名":@"保存到 %@",slot(target)];
    if(renameOnly)a.informativeText=@"只更新全局库中的名字。所有工程都会看到新名称。";
    else if(overwrite)a.informativeText=[NSString stringWithFormat:
        @"将覆盖全局预设「%@」。所有工程下次调用该编号时都会使用新音色。",[self labelForSlot:target]];
    else a.informativeText=@"保存后可在 Chromi AU 中调用。名称留空会显示「未命名」。";
    NSTextField* field=[[NSTextField alloc]initWithFrame:NSMakeRect(0,0,310,26)];
    field.placeholderString=@"预设名称";
    field.usesSingleLineMode=YES;field.lineBreakMode=NSLineBreakByClipping;
    field.stringValue=[self nameForSlot:target];
    a.accessoryView=field;
    NSString* title=renameOnly?@"确定":overwrite?[@"覆盖 " stringByAppendingString:slot(target)]:@"保存";
    NSButton* accept=[a addButtonWithTitle:title];
    if(overwrite)accept.hasDestructiveAction=YES;
    [a addButtonWithTitle:@"取消"];
    a.window.initialFirstResponder=field;
    return a;
}
-(NSModalResponse)presentNameDialog:(NSAlert*)dialog{
    return [dialog runModal];
}
-(void)editSlot:(int)target renameOnly:(BOOL)renameOnly{
    if(![self canEditSlot:target renameOnly:renameOnly])return;
    if(!renameOnly&&rack.view.gesture==2){[self status:@"请先结束手势录制，再保存预设"];return;}
    const unsigned revision=rack.view.recallRevision;
    NSAlert* a=[self nameDialog:target renameOnly:renameOnly];
    NSTextField* field=(NSTextField*)a.accessoryView;
    // Modal input owns space, escape and input-method composition. Keep the
    // destination fixed if a MIDI program change arrives during text entry.
    editing=true;
    auto response=[self presentNameDialog:a];
    editing=false;
    if(response!=NSAlertFirstButtonReturn)return;
    if(running){rack.poll();[self checkMessages];}
    if(renameOnly)[self renameSlot:target name:field.stringValue];
    else [self saveSlot:target name:field.stringValue revision:revision];
}
-(void)choosePC:(int)i{
    if(i<0||i>=chroma::programCount)return;
    if(++nextSelection==0)++nextSelection;
    if(!rack.post({live::SelectSlot,i,0,0,0,nextSelection},running)){
        [self status:@"操作过多，请稍后重试"];return;
    }
    pendingSelection=nextSelection;
    pc=i;
    if(!running)[self checkMessages];
    self.needsDisplay=YES;
}
-(void)stepPreset:(int)step{
    if(pc<0)[self choosePC:step>0?0:chroma::programCount-1];
    else [self choosePC:(pc+step+chroma::programCount)%chroma::programCount];
}
