#pragma once
#include <QCryptographicHash>
#include <QString>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace pgn::social {
// The script a segwit v0 testnet address pays to ("0014..." or "0020..."), or empty if the address is
// not one (wrong prefix, bad characters, bad checksum, other witness version or length).
inline QString segwitV0Script(const QString& address,const QString& hrp=QStringLiteral("tpgn")){
 static constexpr char charset[]="qpzry9x8gf2tvdw0s3jn54khce6mua7l";
 const auto text=address.toLower();
 if(address!=text&&address!=address.toUpper())return {};
 const auto separator=text.lastIndexOf(u'1');
 if(text.size()>90||separator!=hrp.size()||!text.startsWith(hrp)||text.size()-separator-1<7)return {};
 std::vector<std::uint8_t> values;
 for(const auto c:hrp)values.push_back(std::uint8_t(c.unicode()>>5));
 values.push_back(0);
 for(const auto c:hrp)values.push_back(std::uint8_t(c.unicode()&31));
 std::vector<std::uint8_t> data;
 for(qsizetype i=separator+1;i<text.size();++i){
  const auto c=text.at(i).unicode();
  const char* found=c<128?std::char_traits<char>::find(charset,32,char(c)):nullptr;
  if(!found)return {};
  data.push_back(std::uint8_t(found-charset));
 }
 values.insert(values.end(),data.begin(),data.end());
 std::uint32_t check=1;
 static constexpr std::array<std::uint32_t,5> generator{0x3b6a57b2,0x26508e6d,0x1ea119fa,0x3d4233dd,0x2a1462b3};
 for(const auto value:values){
  const auto top=check>>25;check=((check&0x1ffffff)<<5)^value;
  for(int i=0;i<5;++i)if((top>>i)&1)check^=generator[i];
 }
 if(check!=1||data.front()!=0)return {};
 std::vector<std::uint8_t> program;std::uint32_t accumulator=0;int bits=0;
 for(std::size_t i=1;i+6<data.size();++i){
  accumulator=(accumulator<<5)|data[i];bits+=5;
  if(bits>=8){bits-=8;program.push_back(std::uint8_t((accumulator>>bits)&0xff));}
 }
 if(bits>=5||(accumulator&((1u<<bits)-1))||(program.size()!=20&&program.size()!=32))return {};
 const auto bytes=QByteArray(reinterpret_cast<const char*>(program.data()),qsizetype(program.size()));
 return QStringLiteral("00")+QString::number(program.size(),16).rightJustified(2,u'0')+QString::fromLatin1(bytes.toHex());
}
// The leaderboard identity of a script the chain has not enrolled: SHA-256 of the script bytes
// (NativeAuditOperator in the Core). Enrolled scripts show up through the public signing aliases.
inline QString miningOperatorId(const QString& script){
 if(script.isEmpty()||script.size()%2)return {};
 const auto bytes=QByteArray::fromHex(script.toLatin1());
 if(bytes.size()*2!=script.size())return {};
 return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
}
