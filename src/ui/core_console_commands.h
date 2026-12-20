#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <vector>
namespace pgn::ui {
// Generated from the authenticated PGN Core12 help catalogue, with the PGN read commands of the
// current Core (src/rpc/pgn_native.cpp, net.cpp, pgn_explorer.cpp, pgn_leaderboard.inc). Names only:
// no parameters, commands, secrets or request history are executed or saved.
inline QStringList bundledCoreConsoleCommands(){return {
    "abandontransaction",
    "abortprivatebroadcast",
    "abortrescan",
    "addhdkey",
    "addnode",
    "analyzepsbt",
    "backupwallet",
    "bumpfee",
    "clearbanned",
    "combinepsbt",
    "combinerawtransaction",
    "converttopsbt",
    "createmultisig",
    "createpsbt",
    "createrawtransaction",
    "createwallet",
    "createwalletdescriptor",
    "decodepsbt",
    "decoderawtransaction",
    "decodescript",
    "deriveaddresses",
    "descriptorprocesspsbt",
    "disconnectnode",
    "dumptxoutset",
    "encryptwallet",
    "enumeratesigners",
    "estimatesmartfee",
    "exportasmap",
    "finalizepsbt",
    "fundrawtransaction",
    "generatecode",
    "getaddednodeinfo",
    "getaddressesbylabel",
    "getaddressinfo",
    "getaddrmaninfo",
    "getbalance",
    "getbalances",
    "getbestblockhash",
    "getblock",
    "getblockchaininfo",
    "getblockcount",
    "getblockfilter",
    "getblockfrompeer",
    "getblockhash",
    "getblockheader",
    "getblockstats",
    "getblocktemplate",
    "getchainstates",
    "getchaintips",
    "getchaintxstats",
    "getconnectioncount",
    "getdeploymentinfo",
    "getdescriptoractivity",
    "getdescriptorinfo",
    "getdifficulty",
    "gethdkeys",
    "getindexinfo",
    "getmemoryinfo",
    "getmempoolancestors",
    "getmempoolcluster",
    "getmempooldescendants",
    "getmempoolentry",
    "getmempoolinfo",
    "getmininginfo",
    "getnettotals",
    "getnetworkinfo",
    "getnetworkminingpower",
    "getnewaddress",
    "getnodeaddresses",
    "getpeerinfo",
    "getpgnauditactivity",
    "getpgnauditevent",
    "getpgnauditpaymentstate",
    "getpgnauditstate",
    "getpgnbootstraptemplate",
    "getpgncoverage",
    "getpgnexplorerview",
    "getpgngoldauditseed",
    "getpgnleaderboard",
    "getpgnnetworkmetrics",
    "getpgnparticipants",
    "getpgnreportcommit",
    "getpgnreports",
    "getpgnscientifictemplate",
    "getpgnscientificwork",
    "getpgnstate",
    "getpgnticketatlas",
    "getpgnticketrequest",
    "getpgnworkdutystatus",
    "getpgnworkpeers",
    "getpgnworkview",
    "getprioritisedtransactions",
    "getprivatebroadcastinfo",
    "getrawchangeaddress",
    "getrawmempool",
    "getrawtransaction",
    "getreceivedbyaddress",
    "getreceivedbylabel",
    "getresult",
    "getrpcinfo",
    "gettransaction",
    "gettxout",
    "gettxoutproof",
    "gettxoutsetinfo",
    "gettxspendingprevout",
    "getwalletinfo",
    "help",
    "importdescriptors",
    "importmempool",
    "importprunedfunds",
    "joinpsbts",
    "keypoolrefill",
    "listaddressgroupings",
    "listbanned",
    "listdescriptors",
    "listlabels",
    "listlockunspent",
    "listreceivedbyaddress",
    "listreceivedbylabel",
    "listsinceblock",
    "listtransactions",
    "listunspent",
    "listwalletdir",
    "listwallets",
    "loadtxoutset",
    "loadwallet",
    "lockunspent",
    "logging",
    "ping",
    "preciousblock",
    "prioritisetransaction",
    "pruneblockchain",
    "psbtbumpfee",
    "removeprunedfunds",
    "rescanblockchain",
    "restorewallet",
    "savemempool",
    "scanblocks",
    "scantxoutset",
    "send",
    "sendall",
    "sendmany",
    "sendrawtransaction",
    "sendtoaddress",
    "setban",
    "setlabel",
    "setnetworkactive",
    "setwalletflag",
    "signmessage",
    "signmessagewithprivkey",
    "signrawtransactionwithkey",
    "signrawtransactionwithwallet",
    "simulaterawtransaction",
    "stop",
    "submitblock",
    "submitheader",
    "submitpackage",
    "testmempoolaccept",
    "unloadwallet",
    "uptime",
    "utxoupdatepsbt",
    "validateaddress",
    "verifychain",
    "verifycode",
    "verifymessage",
    "verifytxoutproof",
    "waitforblock",
    "waitforblockheight",
    "waitfornewblock",
    "walletcreatefundedpsbt",
    "walletdisplayaddress",
    "walletlock",
    "walletpassphrase",
    "walletpassphrasechange",
    "walletprocesspsbt"
};}

// Inline help of the console. Summaries and arguments follow the Core's own
// declarations (wallet/riecoin-core-upstream-v2606/src/rpc); commands that are
// not listed here keep their full help one F1 away, read from the node itself.
struct ConsoleArgument { QString name, detail; };
struct ConsoleCommandHelp {
    QString name, summary;
    std::vector<ConsoleArgument> arguments;
    bool pgn{}, wallet{};
};
inline const std::vector<ConsoleCommandHelp>& consoleCommandCatalogue()
{
    static const std::vector<ConsoleCommandHelp> catalogue{
        // PGN commands, in the order of the reference panel. All of them only read.
        {"getpgnworkview", "Tickets, audits or the ticket series of the network at one tip.",
         {{"kind", "tickets, audits or ticket_series"}, {"offset", "First row, 0 by default"},
          {"limit", "Rows, 1 to 100 (2048 for ticket_series), 100 by default"}, {"request_id", "Optional: one exact request"}}, true},
        {"getpgnauditactivity", "Audit activity of the whole network.",
         {{"after_height", "Last height you saw; 0 for a fresh snapshot"}, {"limit", "Reports, 1 to 100, 64 by default"},
          {"watched_requests", "Optional JSON array of request IDs to keep following"}}, true},
        {"getpgnauditstate", "Audit progress of committed reports.",
         {{"offset", "First report, 0 by default"}, {"limit", "Reports, 1 to 100, 100 by default"},
          {"request_id", "Optional: one exact report request"}, {"request_ids", "Optional JSON array of 1 to 100 request IDs"},
          {"head_hash", "Optional: require this exact tip"}}, true},
        {"getpgnreports", "Report commitments recorded by the chain.",
         {{"offset", "First report, 0 by default"}, {"limit", "Reports, 1 to 100, 100 by default"},
          {"request_id", "Optional: one exact report request"}}, true},
        {"getpgnstate", "Native issuance, target and assigned ranges at the tip.",
         {{"offset", "First lease, newest first, 0 by default"}, {"limit", "Leases, 1 to 100, 100 by default"},
          {"request_id", "Optional: one exact owned request"}}, true},
        {"getpgnticketatlas", "How tickets spread over the search domain.",
         {{"start", "Optional lower bound, an integer in quotes"}, {"end", "Optional upper bound, exclusive"},
          {"bins", "Display bins, 1 to 512, 256 by default"}}, true},
        {"getpgnnetworkmetrics", "Merit, search rate and audit queue over time.",
         {{"maximum_points", "Samples, 2 to 256, 96 by default"}, {"span_seconds", "History, 60 to 604800 s, one day by default"},
          {"window_seconds", "Rate window, 30 to 86400 s, 600 by default"}}, true},
        {"getpgnleaderboard", "Ranking of productive operators.",
         {{"offset", "First operator, 0 by default"}, {"limit", "Operators, 1 to 100, 100 by default"},
          {"bestblockhash", "Optional: tip of a page to continue"},
          {"period", "total, today_utc, hour_utc, week_utc or month_utc"}}, true},
        {"getpgnparticipants", "Operators admitted by the chain.",
         {{"offset", "First operator, 0 by default"}, {"limit", "Operators, 1 to 100, 100 by default"},
          {"signing_address", "Optional: one exact signing address"}}, true},
        {"getpgnworkdutystatus", "Whether a miner may ask for new work (two-audit rule).",
         {{"signing_address", "The miner's signing address"}}, true},
        {"getpgnauditpaymentstate", "Verified audit credits and the payment cursor.",
         {{"head_hash", "Exact active Gold tip, from getbestblockhash"}, {"offset", "First credit, 0 by default"},
          {"limit", "Credits, up to 1000, 100 by default"}}, true},
        {"getpgngoldauditseed", "Audit seed of an accepted Gold block.",
         {{"height", "Height of the Gold block"}, {"head_hash", "Exact active tip, from getbestblockhash"}}, true},
        {"getpgncoverage", "Scientific coverage: how far ranges are validated without a gap.", {}, true},
        {"getpgnworkpeers", "Peers that speak the PGN Work transport.", {}, true},
        {"getpgnexplorerview", "One block or transaction, as the Blocks tab reads it.",
         {{"kind", "block or transaction"}, {"id", "Block hash or transaction ID"},
          {"blockhash", "Optional: block of the transaction"}, {"offset", "First row, 0 by default"},
          {"limit", "Rows per list, 1 to 25, 25 by default"}}, true},
        // Core commands used most.
        {"help", "Every command, or the full help of one.", {{"command", "Optional: a command name"}}},
        {"getblockchaininfo", "Chain, height, best block and sync state of your node.", {}},
        {"getblockcount", "Height of the best block.", {}},
        {"getbestblockhash", "Hash of the best block.", {}},
        {"getblockhash", "Hash of the block at a height.", {{"height", "Block height"}}},
        {"getblock", "A block, by its hash.", {{"blockhash", "Block hash"}, {"verbosity", "0 hex, 1 summary (default), 2 with transactions"}}},
        {"getblockheader", "A block header, by its hash.", {{"blockhash", "Block hash"}, {"verbose", "true (default), or false for hex"}}},
        {"getresult", "Proof-of-work result of a block.", {{"blockhash", "Block hash"}, {"detailed", "true for every field"}}},
        {"getdifficulty", "Difficulty of the best block.", {}},
        {"getmininginfo", "Mining state of the node.", {}},
        {"getnetworkminingpower", "Estimated mining power of the network.", {{"nblocks", "Blocks to average, 120 by default"}, {"height", "Estimate at this height, -1 for now"}}},
        {"getnetworkinfo", "Version, connections and network state of the node.", {}},
        {"getpeerinfo", "Every connected peer.", {}},
        {"getconnectioncount", "Number of connected peers.", {}},
        {"getmempoolinfo", "Transactions waiting in the mempool.", {}},
        {"getrawmempool", "IDs of the mempool transactions.", {{"verbose", "true for details"}}},
        {"getrawtransaction", "A transaction, by its ID.", {{"txid", "Transaction ID"}, {"verbose", "0 hex (default), 1 decoded"}, {"blockhash", "Optional: its block"}}},
        {"validateaddress", "Checks an address.", {{"address", "The address"}}},
        {"uptime", "Seconds since the node started.", {}},
        {"stop", "Shuts down the node.", {}},
        // Wallet commands: they act on the wallet chosen at the left of the command line.
        {"getwalletinfo", "State of the wallet.", {}, false, true},
        {"getbalances", "Balances of the wallet.", {}, false, true},
        {"getaddressinfo", "What the wallet knows about an address.", {{"address", "The address"}}, false, true},
        {"getnewaddress", "A new receiving address.", {{"label", "Optional label"}}, false, true},
        {"gettransaction", "A wallet transaction.", {{"txid", "Transaction ID"}}, false, true},
        {"listtransactions", "Latest wallet transactions.", {{"label", "\"*\" for every label"}, {"count", "10 by default"}, {"skip", "0 by default"}}, false, true},
        {"listunspent", "Unspent outputs of the wallet.", {{"minconf", "1 by default"}, {"maxconf", "9999999 by default"}}, false, true},
        {"sendtoaddress", "Sends coins to an address.", {{"address", "Destination"}, {"amount", "Amount in coins"}}, false, true},
        {"walletpassphrase", "Unlocks the wallet for a while.", {{"passphrase", "Never kept in the console history"}, {"timeout", "Seconds"}}, false, true},
        {"walletlock", "Locks the wallet.", {}, false, true},
    };
    return catalogue;
}
inline const ConsoleCommandHelp* consoleCommandHelp(const QString& name)
{
    for (const auto& command : consoleCommandCatalogue())
        if (command.name == name) return &command;
    return nullptr;
}
inline QStringList pgnConsoleCommands()
{
    QStringList names;
    for (const auto& command : consoleCommandCatalogue())
        if (command.pgn) names << command.name;
    return names;
}

// What a command changes, in a few words; empty when it only reads. The console
// asks a second Execute before any of these runs.
inline QString consoleCommandChange(const QString& name)
{
    static const QHash<QString, QString> changes{
        {"stop", "shuts down the node"},
        {"invalidateblock", "rejects a block and everything after it"}, {"reconsiderblock", "accepts a rejected block again"},
        {"send", "sends coins"}, {"sendall", "sends coins"}, {"sendmany", "sends coins"}, {"sendtoaddress", "sends coins"},
        {"bumpfee", "replaces a wallet transaction"}, {"psbtbumpfee", "replaces a wallet transaction"},
        {"abandontransaction", "abandons a wallet transaction"},
        {"sendrawtransaction", "broadcasts a transaction"}, {"submitpackage", "broadcasts transactions"},
        {"submitblock", "submits a block"}, {"submitheader", "submits a block header"},
        {"encryptwallet", "encrypts the wallet"}, {"walletpassphrasechange", "changes the wallet passphrase"},
        {"walletpassphrase", "unlocks the wallet"}, {"walletlock", "locks the wallet"},
        {"createwallet", "creates a wallet"}, {"createwalletdescriptor", "adds a wallet descriptor"},
        {"restorewallet", "restores a wallet"}, {"loadwallet", "loads a wallet"}, {"unloadwallet", "unloads a wallet"},
        {"backupwallet", "writes a copy of the wallet to a file"}, {"importdescriptors", "imports keys into the wallet"},
        {"importprunedfunds", "imports funds into the wallet"}, {"removeprunedfunds", "removes funds from the wallet"},
        {"importmempool", "imports a mempool file"}, {"savemempool", "writes the mempool to a file"},
        {"rescanblockchain", "rescans the chain for the wallet"}, {"abortrescan", "stops a wallet rescan"},
        {"dumptxoutset", "writes the UTXO set to a file"}, {"loadtxoutset", "loads a UTXO snapshot"},
        {"keypoolrefill", "changes the wallet's key pool"}, {"setlabel", "changes an address label"},
        {"setwalletflag", "changes a wallet setting"}, {"lockunspent", "locks or unlocks wallet coins"},
        {"addhdkey", "adds a key to the wallet"},
        {"setban", "bans or unbans a peer"}, {"clearbanned", "clears the banned peers"},
        {"disconnectnode", "disconnects a peer"}, {"addnode", "changes the node's peers"},
        {"setnetworkactive", "turns the node's network on or off"}, {"pruneblockchain", "deletes old block files"},
        {"preciousblock", "changes the preferred chain tip"}, {"prioritisetransaction", "changes a transaction's priority"},
        {"abortprivatebroadcast", "stops a private broadcast"}, {"logging", "changes the node's logging"},
    };
    return changes.value(name);
}
// The same question before private keys appear on the screen: whoever reads them owns the coins.
inline QString consoleCommandWarning(const QString& name, const QByteArray& parameters)
{
    const auto args = QJsonDocument::fromJson(parameters).array();
    const bool keys = name == "dumpprivkey" || name == "dumpwallet" || (name == "gethdkeys" && !args.isEmpty()) ||
                      (name == "listdescriptors" && !args.isEmpty() && args.at(0) != QJsonValue(false));
    return keys ? QString("can show private keys: whoever sees them can take your coins") : consoleCommandChange(name);
}
// Commands whose arguments can hold a passphrase or a private key: the console
// history keeps only their name.
inline bool consoleCommandHasSecrets(const QString& name)
{
    static const QSet<QString> secrets{"walletpassphrase", "walletpassphrasechange", "encryptwallet", "createwallet",
        "restorewallet", "importdescriptors", "importprivkey", "importmulti", "importwallet", "sethdseed", "addhdkey",
        "dumpprivkey", "dumpwallet", "signmessagewithprivkey", "signrawtransactionwithkey", "createwalletdescriptor",
        "generatecode", "verifycode"};
    return secrets.contains(name);
}

// One click: read-only commands, run at once on the right scope.
struct ConsoleQuickCommand { QString label, line; bool wallet{}; };
inline std::vector<ConsoleQuickCommand> consoleQuickCommands()
{
    return {{"Chain", "getblockchaininfo"}, {"Tickets", "getpgnworkview tickets 0 10"},
            {"Audits", "getpgnauditactivity"}, {"Metrics", "getpgnnetworkmetrics"},
            {"Leaderboard", "getpgnleaderboard 0 10"}, {"Balances", "getbalances", true},
            {"All commands", "help"}};
}

// The command line, as in Bitcoin Core's console: a method, then its arguments
// separated by spaces. Each argument is sent exactly as typed: numbers, true,
// false, null, [arrays] and {objects} as JSON, "quoted" or 'quoted' text and
// bare words as JSON strings. Numbers keep their exact digits, never a double.
struct ConsoleCommandLine {
    QString method, error;
    QByteArray parameters{"[]"};
    struct Span { qsizetype begin{}, end{}; };
    std::vector<Span> arguments;  // positions in the line, for the inline help
    Span methodSpan;
};
inline bool isConsoleJsonNumber(const QString& token)
{
    static const QRegularExpression number("^-?(0|[1-9][0-9]*)(\\.[0-9]+)?([eE][+-]?[0-9]+)?$");
    return number.match(token).hasMatch();
}
inline QByteArray consoleJsonString(const QString& text)
{
    QString out{"\""};
    for (const QChar c : text) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c == '\r') out += "\\r";
        else if (c.unicode() < 0x20) out += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QChar(u'0'));
        else out += c;  // surrogate pairs stay together until the single UTF-8 conversion
    }
    return (out + "\"").toUtf8();
}
inline ConsoleCommandLine parseConsoleCommandLine(const QString& line)
{
    ConsoleCommandLine out;
    qsizetype at = 0;
    const auto n = line.size();
    const auto skip = [&] { while (at < n && line[at].isSpace()) ++at; };
    skip();
    out.methodSpan.begin = at;
    while (at < n && !line[at].isSpace()) ++at;
    out.methodSpan.end = at;
    out.method = line.mid(out.methodSpan.begin, at - out.methodSpan.begin);
    QList<QByteArray> values;
    for (skip(); at < n; skip()) {
        const int index = int(values.size()) + 1;
        const auto begin = at;
        const QChar first = line[at];
        QByteArray value;
        if (first == '"') {
            bool escaped = false, closed = false;
            for (++at; at < n; ++at) {
                if (escaped) escaped = false;
                else if (line[at] == '\\') escaped = true;
                else if (line[at] == '"') { closed = true; ++at; break; }
            }
            if (!closed) { out.error = QString("Argument %1: the closing quote \" is missing").arg(index); return out; }
            value = line.mid(begin, at - begin).toUtf8();
            if (!QJsonDocument::fromJson("[" + value + "]").isArray()) { out.error = QString("Argument %1 is not a valid quoted text").arg(index); return out; }
        } else if (first == '\'') {
            const auto close = line.indexOf('\'', at + 1);
            if (close < 0) { out.error = QString("Argument %1: the closing quote ' is missing").arg(index); return out; }
            value = consoleJsonString(line.mid(at + 1, close - at - 1));
            at = close + 1;
        } else if (first == '[' || first == '{') {
            int depth = 0; bool quoted = false, escaped = false;
            for (; at < n; ++at) {
                const QChar c = line[at];
                if (quoted) { if (escaped) escaped = false; else if (c == '\\') escaped = true; else if (c == '"') quoted = false; continue; }
                if (c == '"') quoted = true;
                else if (c == '[' || c == '{') ++depth;
                else if (c == ']' || c == '}') { if (--depth == 0) { ++at; break; } }
            }
            if (depth != 0) { out.error = QString("Argument %1: a closing %2 is missing").arg(index).arg(first == '[' ? "]" : "}"); return out; }
            value = line.mid(begin, at - begin).toUtf8();
            if (QJsonDocument::fromJson("[" + value + "]").isNull()) { out.error = QString("Argument %1 is not valid JSON").arg(index); return out; }
        } else {
            while (at < n && !line[at].isSpace()) ++at;
            const auto word = line.mid(begin, at - begin);
            value = isConsoleJsonNumber(word) || word == "true" || word == "false" || word == "null" ? word.toUtf8() : consoleJsonString(word);
        }
        if (at < n && !line[at].isSpace()) { out.error = QString("Argument %1: put a space after it").arg(index); return out; }
        values.append(value);
        out.arguments.push_back({begin, at});
    }
    out.parameters = "[" + values.join(',') + "]";
    return out;
}
// The command line again, for the history: only the name for a command with secrets.
inline QString consoleHistoryLine(const QString& line)
{
    const auto parsed = parseConsoleCommandLine(line);
    if (consoleCommandHasSecrets(parsed.method)) return parsed.method;
    return line.trimmed();
}

// A close known name for a mistyped command (one to three letters apart).
inline QString consoleSuggestion(const QString& method, const QStringList& names)
{
    QString best;
    int bestDistance = 4;
    for (const auto& name : names) {
        if (std::abs(int(name.size()) - int(method.size())) >= bestDistance) continue;
        std::vector<int> row(method.size() + 1);
        for (int j = 0; j <= method.size(); ++j) row[j] = j;
        for (int i = 1; i <= name.size(); ++i) {
            int diagonal = row[0];
            row[0] = i;
            for (int j = 1; j <= method.size(); ++j) {
                const int above = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (name[i - 1] == method[j - 1] ? 0 : 1)});
                diagonal = above;
            }
        }
        if (row[method.size()] < bestDistance) { bestDistance = row[method.size()]; best = name; }
    }
    return best;
}

// A failure in plain words: a title, then what to do. Core errors arrive as
// "Core RPC error (code): message" (wallet/core_rpc.h).
struct ConsoleFailure { QString title, detail; };
inline ConsoleFailure explainConsoleFailure(const QString& method, const QString& error, const QStringList& names)
{
    static const QRegularExpression core("^Core RPC error \\((-?\\d+)\\): (.*)$", QRegularExpression::DotMatchesEverythingOption);
    const auto match = core.match(error);
    if (!match.hasMatch()) {
        if (error == "Verified Core connection required")
            return {"The node is not ready.", "Start the node, or wait until it has finished starting, then try again. With Displayed wallet, a wallet must be open too."};
        if (error == "Core is unavailable") return {"The node is not running.", "Start the node from the Wallet tab, then try again."};
        if (error.startsWith("Core RPC response exceeds"))
            return {"The answer is too large for the console.", error + ". Ask for a smaller page, for example with a lower limit."};
        if (error.startsWith("Core RPC read failed")) return {"The node did not answer.", error};
        return {error, {}};
    }
    const int code = match.captured(1).toInt();
    const auto message = match.captured(2).trimmed();
    switch (code) {
    case -32601: {
        const auto close = consoleSuggestion(method, names);
        return {QString("Unknown command: %1.").arg(method),
                close.isEmpty() ? QString("Type help to list every command.") : QString("Did you mean %1? Type help to list every command.").arg(close)};
    }
    case -1:
        if (message.startsWith(method))
            return {QString("Wrong arguments for %1.").arg(method), "Usage:\n" + message};
        return {QString("%1 could not run.").arg(method), message};
    case -3: return {"An argument has the wrong type.", message + "\nPut text in quotes and leave numbers bare."};
    case -8: case -32602: return {"An argument is not valid.", message};
    case -5: return {"Invalid address or key.", message};
    case -4: return {"Wallet error.", message};
    case -6: return {"Not enough funds.", message};
    case -13: return {"The wallet is locked.", "Unlock it first (walletpassphrase), then try again."};
    case -14: return {"Wrong wallet passphrase.", message};
    case -18: return {"No such wallet is loaded.", message + "\nChoose Displayed wallet at the left of the command line, or open a wallet first."};
    case -19: return {"Several wallets are loaded.", "Choose Displayed wallet at the left of the command line."};
    case -28: return {"The node is still starting.", message + "\nTry again in a moment."};
    case -9: return {"The node has no peers.", message};
    case -10: return {"The node is still downloading blocks.", message};
    case -25: case -26: case -27: return {"The transaction was not accepted.", message};
    default: return {QString("Core refused %1 (error %2).").arg(method).arg(code), message};
    }
}

// The JSON of a reply, read once for display. Numbers and strings keep their
// exact text and every node its place in the reply, so a copy is byte-exact.
struct ConsoleJsonNode {
    enum Kind : quint8 { Object, Array, String, Number, Literal };
    Kind kind{Literal};
    QString key, text;            // member name or [index]; scalar text (strings decoded)
    qsizetype begin{}, end{};     // span in the reply
    qsizetype count{};            // members or items, including those not kept
    std::vector<ConsoleJsonNode> children;
};
class ConsoleJsonReader {
public:
    // Keeps at most nodeLimit nodes, none deeper than keptDepth; the rest is still read and counted.
    explicit ConsoleJsonReader(const QByteArray& bytes, int nodeLimit = 4000, int keptDepth = 64)
        : bytes_(bytes), budget_(nodeLimit), keptDepth_(keptDepth) {}
    bool read(ConsoleJsonNode& root)
    {
        at_ = 0;
        space();
        if (!value(root, 0)) return false;
        space();
        return at_ == bytes_.size();
    }
    bool truncated() const { return truncated_; }
private:
    void space() { while (at_ < bytes_.size() && (bytes_[at_] == ' ' || bytes_[at_] == '\n' || bytes_[at_] == '\r' || bytes_[at_] == '\t')) ++at_; }
    bool string(QString* out)
    {
        if (at_ >= bytes_.size() || bytes_[at_] != '"') return false;
        QByteArray plain;
        for (++at_; at_ < bytes_.size(); ++at_) {
            const char c = bytes_[at_];
            if (c == '"') { if (out) *out += QString::fromUtf8(plain); ++at_; return true; }
            if (c != '\\') { plain += c; continue; }
            if (++at_ >= bytes_.size()) return false;
            const char e = bytes_[at_];
            if (e == 'u') {
                if (at_ + 4 >= bytes_.size()) return false;
                bool ok = false;
                const auto unit = QByteArray(bytes_.constData() + at_ + 1, 4).toUShort(&ok, 16);
                if (!ok) return false;
                at_ += 4;
                if (out) { *out += QString::fromUtf8(plain); plain.clear(); *out += QChar(unit); }
                continue;
            }
            const char* from = "\"\\/bfnrt";
            const char* to = "\"\\/\b\f\n\r\t";
            const char* hit = std::strchr(from, e);
            if (!hit || !e) return false;
            plain += to[hit - from];
        }
        return false;
    }
    bool value(ConsoleJsonNode& node, int depth)
    {
        if (depth > 64 || at_ >= bytes_.size()) return false;
        node.begin = at_;
        const char c = bytes_[at_];
        if (c == '{' || c == '[') {
            const bool object = c == '{';
            node.kind = object ? ConsoleJsonNode::Object : ConsoleJsonNode::Array;
            ++at_;
            space();
            if (at_ < bytes_.size() && bytes_[at_] == (object ? '}' : ']')) { ++at_; node.end = at_; return true; }
            for (;;) {
                ConsoleJsonNode child;
                if (object) {
                    if (!string(&child.key)) return false;
                    space();
                    if (at_ >= bytes_.size() || bytes_[at_] != ':') return false;
                    ++at_;
                    space();
                } else child.key = QString("[%1]").arg(node.count);
                if (!value(child, depth + 1)) return false;
                ++node.count;
                // The reply's own members get their own budget: a large first member never hides the next ones.
                int& pool = depth == 0 ? top_ : budget_;
                if (depth < keptDepth_ && pool > 0) { --pool; node.children.push_back(std::move(child)); }
                else if (depth < keptDepth_) truncated_ = true;
                space();
                if (at_ < bytes_.size() && bytes_[at_] == ',') { ++at_; space(); continue; }
                if (at_ < bytes_.size() && bytes_[at_] == (object ? '}' : ']')) { ++at_; node.end = at_; return true; }
                return false;
            }
        }
        if (c == '"') {
            node.kind = ConsoleJsonNode::String;
            if (!string(&node.text)) return false;
            node.end = at_;
            return true;
        }
        while (at_ < bytes_.size() && bytes_[at_] && !std::strchr(",]} \n\r\t", bytes_[at_])) ++at_;
        node.end = at_;
        node.text = QString::fromUtf8(bytes_.mid(node.begin, at_ - node.begin));
        if (node.text == "true" || node.text == "false" || node.text == "null") node.kind = ConsoleJsonNode::Literal;
        else if (isConsoleJsonNumber(node.text)) node.kind = ConsoleJsonNode::Number;
        else return false;
        return true;
    }
    const QByteArray bytes_;  // a copy: implicitly shared, never dangling
    qsizetype at_{};
    int budget_, keptDepth_, top_{2000};
    bool truncated_{};
};
// The "result" of a JSON-RPC reply, as its exact bytes.
inline std::optional<QByteArray> consoleReplyResult(const QByteArray& reply)
{
    ConsoleJsonNode root;
    ConsoleJsonReader reader(reply, 64, 1);
    if (!reader.read(root) || root.kind != ConsoleJsonNode::Object) return std::nullopt;
    for (const auto& member : root.children)
        if (member.key == "result") return reply.mid(member.begin, member.end - member.begin);
    return std::nullopt;
}
}
