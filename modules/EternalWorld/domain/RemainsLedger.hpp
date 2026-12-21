#pragma once
#include "EternalSDK/World/native_remains_abi.h"
#include <sqlite3.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace eternal::world {
// Auxiliary database belonging only to World. No change to the land schema.
// Only one server thread may use it. A death is a single bounded transaction.
class RemainsLedger final {
    sqlite3* db_{};
    static void ok(int rc) {
        if(rc!=SQLITE_OK) throw std::runtime_error("World remains storage error");
    }
    void exec(const char* sql) {ok(sqlite3_exec(db_,sql,nullptr,nullptr,nullptr));}
    struct Query {
        sqlite3_stmt* q{};
        Query(sqlite3* db,const char* sql){ok(sqlite3_prepare_v2(db,sql,-1,&q,nullptr));}
        ~Query(){sqlite3_finalize(q);}
        Query(const Query&)=delete;
        Query& operator=(const Query&)=delete;
        void blob(int i,const void* p,int n){ok(sqlite3_bind_blob(q,i,p,n,SQLITE_TRANSIENT));}
        void number(int i,int64_t n){ok(sqlite3_bind_int64(q,i,n));}
        int64_t value(int i)const{return sqlite3_column_int64(q,i);}
        bool row(){
            const int rc=sqlite3_step(q);
            if(rc==SQLITE_ROW)return true;
            if(rc==SQLITE_DONE)return false;
            throw std::runtime_error("World remains statement failed");
        }
    };
    int64_t scalar(const char* sql){
        Query q(db_,sql);
        if(!q.row())throw std::runtime_error("Missing remains metadata");
        return q.value(0);
    }
    static bool valid(const EwRemainsOriginal& r,int64_t now){
        return (r.owner.low||r.owner.high)&&r.entity_id&&r.source_id&&r.entity_id!=-1&&r.source_id!=-1&&
            r.entity_id!=r.source_id&&r.dimension>=0&&r.dimension<=2&&r.length&&r.length<=EW_REMAINS_BYTES&&
            r.died_ms>0&&r.died_ms<=now&&now-r.died_ms<EW_REMAINS_MS;
    }
public:
    explicit RemainsLedger(const std::filesystem::path& path) {
        const auto file=path.u8string();
        const bool exists=std::filesystem::exists(path);
        try {
            ok(sqlite3_open_v2(reinterpret_cast<const char*>(file.c_str()),&db_,
                SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW|(exists?0:SQLITE_OPEN_CREATE),nullptr));
            ok(sqlite3_busy_timeout(db_,20));
            exec("PRAGMA trusted_schema=OFF; PRAGMA synchronous=FULL;");
            if(!exists){
                exec("BEGIN IMMEDIATE");
                if(scalar("PRAGMA application_id")||scalar("PRAGMA user_version")||
                   scalar("SELECT count(*) FROM sqlite_schema"))throw std::runtime_error("Nonempty remains store");
                exec("CREATE TABLE originals("
                     "world BLOB NOT NULL CHECK(length(world)=16),entity INTEGER NOT NULL,"
                     "source INTEGER NOT NULL,owner BLOB NOT NULL CHECK(length(owner)=16),"
                     "dimension INTEGER NOT NULL CHECK(dimension BETWEEN 0 AND 2),"
                     "died INTEGER NOT NULL CHECK(died>0),nbt BLOB NOT NULL CHECK(length(nbt) BETWEEN 1 AND 4096),"
                     "PRIMARY KEY(world,entity)) STRICT, WITHOUT ROWID;"
                     "PRAGMA application_id=1163349330; PRAGMA user_version=1; COMMIT;");
            }
            if(scalar("PRAGMA application_id")!=1163349330||scalar("PRAGMA user_version")!=1||
               scalar("SELECT count(*) FROM sqlite_schema WHERE type IN ('view','trigger') OR "
                      "(type='table' AND name!='originals')")||
               scalar("SELECT count(*) FROM originals")>EW_REMAINS_CAP)
                throw std::runtime_error("Unexpected remains database");
        }catch(...){if(db_)sqlite3_close_v2(db_);db_=nullptr;throw;}
    }
    ~RemainsLedger(){sqlite3_close_v2(db_);}
    RemainsLedger(const RemainsLedger&)=delete;
    RemainsLedger& operator=(const RemainsLedger&)=delete;

    EcStatus keep(EcId128 save,const EwRemainsOriginal* rows,uint32_t count,int64_t now) {
        if(!(save.low||save.high)||!rows||!count||count>EW_REMAINS_BATCH||now<=0)return EC_INVALID_ARGUMENT;
        for(uint32_t i=0;i<count;++i){
            const auto& r=rows[i];
            if(!valid(r,now)||r.died_ms!=rows->died_ms||r.source_id!=rows->source_id||
               r.dimension!=rows->dimension||r.owner.low!=rows->owner.low||r.owner.high!=rows->owner.high)
                return EC_INVALID_ARGUMENT;
        }
        exec("BEGIN IMMEDIATE");
        struct Rollback{sqlite3* db;~Rollback(){if(db)sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);}} tx{db_};
        Query prune(db_,"DELETE FROM originals WHERE died<=?");
        prune.number(1,now-EW_REMAINS_MS);prune.row();
        if(scalar("SELECT count(*) FROM originals")+count>EW_REMAINS_CAP)return EC_LIMIT_EXCEEDED;
        Query insert(db_,"INSERT INTO originals VALUES(?,?,?,?,?,?,?) ON CONFLICT(world,entity) DO NOTHING");
        for(uint32_t i=0;i<count;++i){
            const auto& r=rows[i];
            insert.blob(1,&save,sizeof(save));insert.number(2,r.entity_id);insert.number(3,r.source_id);
            insert.blob(4,&r.owner,sizeof(r.owner));insert.number(5,r.dimension);insert.number(6,r.died_ms);
            insert.blob(7,r.nbt,static_cast<int>(r.length));insert.row();
            if(sqlite3_changes(db_)!=1)return EC_CONFLICT;
            ok(sqlite3_reset(insert.q));
        }
        exec("COMMIT");tx.db=nullptr;
        return EC_OK;
    }
    EcStatus load(EcId128 save,EwRemainsOriginal* rows,uint32_t capacity,uint32_t* used,int64_t now){
        if(!used)return EC_INVALID_ARGUMENT;
        *used=0;
        if(!(save.low||save.high)||!rows||!capacity||capacity>EW_REMAINS_CAP||now<=0)return EC_INVALID_ARGUMENT;
        Query q(db_,"SELECT entity,source,owner,dimension,died,nbt FROM originals "
                    "WHERE world=? AND died>? AND died<=? ORDER BY entity");
        q.blob(1,&save,sizeof(save));q.number(2,now-EW_REMAINS_MS);q.number(3,now);
        uint32_t n=0;
        while(q.row()){
            if(n>=capacity)return EC_BUFFER_TOO_SMALL;
            auto& r=rows[n++];
            r.entity_id=q.value(0);r.source_id=q.value(1);r.died_ms=q.value(4);
            if(q.value(3)<0||q.value(3)>2)return EC_STORAGE_FAILURE;
            r.dimension=static_cast<int32_t>(q.value(3));
            const auto* owner=sqlite3_column_blob(q.q,2);
            const auto* bytes=sqlite3_column_blob(q.q,5);
            const auto size=sqlite3_column_bytes(q.q,5);
            if(!owner||sqlite3_column_bytes(q.q,2)!=sizeof(r.owner)||!bytes||size<=0||
               size>static_cast<int>(EW_REMAINS_BYTES))return EC_STORAGE_FAILURE;
            std::memcpy(&r.owner,owner,sizeof(r.owner));r.length=static_cast<uint32_t>(size);
            std::memcpy(r.nbt,bytes,r.length);
            if(!valid(r,now))return EC_STORAGE_FAILURE;
        }
        *used=n;return EC_OK;
    }
};
}
