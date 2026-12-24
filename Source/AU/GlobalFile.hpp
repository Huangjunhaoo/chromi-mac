#pragma once
#import <Foundation/Foundation.h>
#include "../Standalone/core/bank.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace study {
// Non-render threads only. The caller holds one Lock across read, validation,
// merge and write. Other readers may observe either complete revision.
class GlobalFile {
public:
    using Buffer=std::vector<std::uint8_t>;
    class Lock {
        friend class GlobalFile;
        int fd=-1;
    public:
        Lock()=default;
        Lock(const Lock&)=delete;
        Lock& operator=(const Lock&)=delete;
        ~Lock(){if(fd>=0)::close(fd);}
    };

    GlobalFile(){
        @autoreleasepool {
            if(auto path=NSHomeDirectory().fileSystemRepresentation)home=path;
        }
    }
    bool lock(Lock& held)const{
        if(held.fd>=0)return false;
        File dir{directory(true)};
        if(dir.fd<0)return false;
        File guard{::openat(dir.fd,".Programs.lock",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600)};
        struct stat info{};
        if(guard.fd<0||::fstat(guard.fd,&info)||!S_ISREG(info.st_mode))return false;
        for(int attempt=0;::flock(guard.fd,LOCK_EX|LOCK_NB)!=0;++attempt){
            if((errno!=EWOULDBLOCK&&errno!=EINTR)||attempt>=50)return false;
            ::usleep(5000);
        }
        held.fd=guard.fd;guard.fd=-1;
        return true;
    }
    bool read(Buffer& out)const{
        out.clear();
        File dir{directory(false)};
        return dir.fd<0?errno==ENOENT:readAt(dir.fd,out);
    }
    bool write(const Buffer& bytes)const{
        if(bytes.size()<16||bytes.size()>chroma::Bank::maxNamedSize)return false;
        File dir{directory(false)};
        Buffer old;
        if(dir.fd<0||!readAt(dir.fd,old))return false;
        if(old==bytes)return true;
        if(!old.empty()&&!replace(dir.fd,"Programs.previous.ccbk",old))return false;
        return replace(dir.fd,name,bytes);
    }
    bool changed()const{return seen!=stamp();}
    void acknowledge()const{seen=stamp();}
private:
    static constexpr auto name="Programs.ccbk";
    std::string home;
    struct File {
        int fd;
        ~File(){if(fd>=0)::close(fd);}
    };
    struct Stamp {
        dev_t device{};
        ino_t inode{};
        off_t size{};
        time_t sec{};
        long nsec{};
        int error{};
        bool operator==(const Stamp&)const=default;
    };
    mutable Stamp seen{};
    Stamp stamp()const{
        File dir{directory(false)};
        struct stat s{};
        if(dir.fd<0||::fstatat(dir.fd,name,&s,AT_SYMLINK_NOFOLLOW))
            return {.error=errno==ENOENT?0:errno};
        return {s.st_dev,s.st_ino,s.st_size,s.st_mtimespec.tv_sec,s.st_mtimespec.tv_nsec};
    }
    int directory(bool create)const{
        if(home.empty()||home.front()!='/'){errno=EINVAL;return -1;}
        constexpr int flags=O_RDONLY|O_CLOEXEC|O_DIRECTORY;
        int dir=::open(home.c_str(),flags);
        if(dir<0)return -1;
        for(auto part:{"Library","Application Support","Chicken Chukka","Chromi"}){
            int next=-1;
            if(!create||::mkdirat(dir,part,0700)==0||errno==EEXIST)
                next=::openat(dir,part,flags|O_NOFOLLOW);
            int error=errno;
            ::close(dir);
            if(next<0){errno=error;return -1;}
            dir=next;
        }
        return dir;
    }
    static bool readAt(int dir,Buffer& out){
        File file{::openat(dir,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK)};
        if(file.fd<0){
            if(errno!=ENOENT)return false;
            // A missing primary beside a backup is not an empty first run.
            struct stat backup{};
            return ::fstatat(dir,"Programs.previous.ccbk",&backup,AT_SYMLINK_NOFOLLOW)<0&&errno==ENOENT;
        }
        struct stat info{};
        if(::fstat(file.fd,&info)||!S_ISREG(info.st_mode)||info.st_size<16||
           info.st_size>off_t(chroma::Bank::maxNamedSize))return false;
        Buffer data(std::size_t(info.st_size));
        for(std::size_t pos=0;pos<data.size();){
            ssize_t n=::read(file.fd,data.data()+pos,data.size()-pos);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)return false;
            pos+=std::size_t(n);
        }
        unsigned char extra;
        ssize_t n;
        do{n=::read(file.fd,&extra,1);}while(n<0&&errno==EINTR);
        if(n!=0)return false;
        out.swap(data);
        return true;
    }
    static bool replace(int dir,const char* leaf,const Buffer& bytes){
        struct stat s{};
        if(::fstatat(dir,leaf,&s,AT_SYMLINK_NOFOLLOW)==0){
            if(!S_ISREG(s.st_mode))return false;
        }else if(errno!=ENOENT)return false;
        char tmp[48];
        std::snprintf(tmp,sizeof tmp,".Programs-%08x%08x.tmp",arc4random(),arc4random());
        File file{::openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600)};
        if(file.fd<0)return false;
        std::size_t pos=0;
        while(pos<bytes.size()){
            ssize_t n=::write(file.fd,bytes.data()+pos,bytes.size()-pos);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)break;
            pos+=std::size_t(n);
        }
        if(pos==bytes.size()&&::fsync(file.fd)==0&&::renameat(dir,tmp,dir,leaf)==0)return true;
        ::unlinkat(dir,tmp,0);
        return false;
    }
};
}
