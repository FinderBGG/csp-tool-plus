bool RequestInkSample()noexcept{
    Exclusive lock(control);
    const auto service=OwnedBridge::state.load();
    if(!service||!service->active.load())return false;
    try{return service->ArmSmallInk();}
    catch(...){Message(L"有墨小批取样未能启动。");return false;}
}
bool SaveOwnedCpu()noexcept{
    Exclusive lock(control);auto s=OwnedBridge::state.load();
    if(!s||!EnsureDirectory()){Message(L"无法打开短测记录目录。");return false;}
    try{
        bool saved=false,inkOK=false;
        try{saved=s->Save(outputDirectory);}catch(...){}
        try{inkOK=s->SaveSmallInk(outputDirectory);}catch(...){}
        const auto ink=s->SmallInkStatus();
        wchar_t path[1300]{};
        swprintf_s(path,L"%s\\owned-status-%lu-%llu.json",outputDirectory,GetCurrentProcessId(),GetTickCount64());
        FILE* f=nullptr;if(_wfopen_s(&f,path,L"wx")||!f){Message(L"短测状态文件创建失败，可再次保存。");return false;}
        fprintf(f,"{\"plugin_candidate\":\"R134\",\"pid\":%lu,\"creation_filetime\":\"%llu\",\"qpc\":%lld,",GetCurrentProcessId(),CreationTime(),Qpc());
        Drawing::Flush();Drawing::Write(f);OwnedBridge::Write(f);
        const bool reportOK=BrushLabInkStatus::Write(f,ink,inkOK) &&
                fprintf(f,"\"snapshots_saved\":%s}\n",saved?"true":"false")>=0 && !ferror(f);
        const bool closed=fclose(f)==0;
        const bool ok=saved && inkOK && reportOK && closed;
        if(!reportOK||!closed)Message(L"短测状态文件写入失败，可再次保存。");
        else if(!saved)Message(L"部分任务快照保存失败。有墨小批状态见面板。");
        else if(!inkOK)Message(L"原任务快照已保存。有墨小批保存失败，可再次保存。");
        else Message(L"短测状态与已取得的任务快照已保存。");
        Log(ok?L"owned_cpu_saved bounded_snapshots_and_status":L"owned_cpu_save_failed");
        return ok;
    }catch(...){Message(L"任务快照保存失败。");return false;}
}
