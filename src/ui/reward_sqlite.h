#pragma once
#include <QByteArray>
#include <QString>
#include <QVariant>
#include <QVector>
#include <memory>
#include <sqlite3.h>

namespace pgn::ui::rewards {
// The rewards store speaks to SQLite itself, as the bookings and the mining journal do: Qt SQL is not part of the Qt that
// Ubuntu testers install, and a Beta 141 that needed it would not start there (20 Dec 2026). The calls keep the shape the
// store had with Qt SQL; the file on disk is the same SQLite file.
class SqlBase {
public:
    SqlBase()=default;
    explicit SqlBase(sqlite3* db):db_(db){}
    sqlite3* handle()const{return db_;}
    bool isOpen()const{return db_;}
    bool transaction(){return run("BEGIN");}
    bool commit(){return run("COMMIT");}
    bool rollback(){return run("ROLLBACK");}
    QString error()const{return db_?QString::fromUtf8(sqlite3_errmsg(db_)):QString("no database");}
private:
    bool run(const char* sql){return db_&&sqlite3_exec(db_,sql,nullptr,nullptr,nullptr)==SQLITE_OK;}
    sqlite3* db_{};
};

class SqlQuery {
public:
    explicit SqlQuery(const SqlBase& base):db_(base.handle()){}
    ~SqlQuery(){finish();if(stmt_)sqlite3_finalize(stmt_);}
    SqlQuery(const SqlQuery&)=delete;SqlQuery& operator=(const SqlQuery&)=delete;
    void setForwardOnly(bool){}
    bool prepare(const QString& sql){
        if(stmt_){sqlite3_finalize(stmt_);stmt_=nullptr;}values_.clear();row_=first_=complete_=false;
        if(!db_)return false;const auto text=sql.toUtf8();
        return sqlite3_prepare_v2(db_,text.constData(),int(text.size()),&stmt_,nullptr)==SQLITE_OK&&stmt_;
    }
    void addBindValue(const QVariant& value){values_.append(value);}
    void bindValue(int index,const QVariant& value){if(index>=values_.size())values_.resize(index+1);values_[index]=value;}
    // Runs the prepared statement; a row it gives is read by next().
    bool exec(){
        if(!stmt_)return false;sqlite3_reset(stmt_);sqlite3_clear_bindings(stmt_);row_=first_=complete_=false;
        for(int i=0;i<values_.size();++i)if(!bind(i+1,values_[i]))return false;
        const int rc=sqlite3_step(stmt_);
        if(rc==SQLITE_ROW){row_=first_=true;return true;}
        if(rc==SQLITE_DONE){complete_=true;sqlite3_reset(stmt_);return true;}
        sqlite3_reset(stmt_);return false;
    }
    bool exec(const QString& sql){return prepare(sql)&&exec();}
    bool next(){
        if(!stmt_)return false;
        if(first_){first_=false;return row_;}
        if(!row_)return false;
        const int rc=sqlite3_step(stmt_);
        if(rc==SQLITE_ROW)return true;
        complete_=rc==SQLITE_DONE;
        row_=false;sqlite3_reset(stmt_);return false;
    }
    bool completed()const{return complete_;}
    // Ends a reading early, so that the statement holds no lock on the file.
    void finish(){if(stmt_)sqlite3_reset(stmt_);row_=first_=false;}
    QVariant value(int column)const{
        if(!stmt_||!row_)return {};
        switch(sqlite3_column_type(stmt_,column)){
        case SQLITE_INTEGER:return QVariant(qlonglong(sqlite3_column_int64(stmt_,column)));
        case SQLITE_FLOAT:return QVariant(sqlite3_column_double(stmt_,column));
        case SQLITE_TEXT:return QVariant(QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(stmt_,column)),sqlite3_column_bytes(stmt_,column)));
        case SQLITE_BLOB:return QVariant(QByteArray(static_cast<const char*>(sqlite3_column_blob(stmt_,column)),sqlite3_column_bytes(stmt_,column)));
        default:return {};}
    }
private:
    bool bind(int index,const QVariant& v){
        if(!v.isValid()||v.isNull())return sqlite3_bind_null(stmt_,index)==SQLITE_OK;
        switch(v.typeId()){
        case QMetaType::Bool:case QMetaType::Int:case QMetaType::UInt:case QMetaType::Long:case QMetaType::LongLong:
        case QMetaType::Short:case QMetaType::UShort:case QMetaType::Char:case QMetaType::UChar:case QMetaType::SChar:
            return sqlite3_bind_int64(stmt_,index,v.toLongLong())==SQLITE_OK;
        case QMetaType::ULong:case QMetaType::ULongLong:return sqlite3_bind_int64(stmt_,index,sqlite3_int64(v.toULongLong()))==SQLITE_OK;
        case QMetaType::Double:case QMetaType::Float:return sqlite3_bind_double(stmt_,index,v.toDouble())==SQLITE_OK;
        case QMetaType::QByteArray:{const auto bytes=v.toByteArray();return sqlite3_bind_blob(stmt_,index,bytes.constData(),int(bytes.size()),SQLITE_TRANSIENT)==SQLITE_OK;}
        default:{const auto text=v.toString().toUtf8();return sqlite3_bind_text(stmt_,index,text.constData(),int(text.size()),SQLITE_TRANSIENT)==SQLITE_OK;}}
    }
    sqlite3* db_{};sqlite3_stmt* stmt_{};QVector<QVariant> values_;bool row_{},first_{},complete_{};
};
}
