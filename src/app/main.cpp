#include "ui/render/network_status_label.h"
#include "science/record_submissions.h"
#include "app/horizon_application.h"
#include "app/live_gpu_sampler.h"
#include "app/horizon_user_paths.h"
#include "app/horizon_startup.h"
#include "app/horizon_c3_executor.h"
#include "app/horizon_gold_gateway.h"
#include "app/horizon_startup_role.h"
#include "app/horizon_first_run.h"
#include "app/horizon_first_run_core.h"
#include "ui/first_run_overlay.h"
#include "ui/first_start_card.h"
#include "wallet/existing_wallet_discovery.h"
#include "wallet/managed_core_profile.h"
#include "app/horizon_light_configuration.h"
#include "app/horizon_light_social.h"
#include "app/horizon_light_gateway.h"
#include "app/horizon_light_status.h"
#include "app/horizon_light_wallet.h"
#include "app/horizon_portable_social.h"
#include "app/horizon_profile_activity.h"
#include "app/horizon_public_name_log.h"
#include "app/computer_network.h"
#include "app/horizon_error_boxes.h"
#include "app/horizon_light_worker.h"
#include "app/horizon_card_workers.h"
#include "app/horizon_diagnostics.h"
#include "app/paired_report_retry.h"
#include "ui/horizon_role_selector.h"
#include "ui/click_focus.h"
#include "ui/horizon_light_mining_view.h"
#include "ui/number_lens_view.h"
#include "app/horizon_update_selector.h"
#include "app/horizon_ui_lease.h"
#include "app/horizon_home.h"
#include "app/horizon_migration.h"
#include "app/exit_guard.h"
#include "app/horizon_child_job.h"
#include "app/horizon_reset_request.h"
#include "app/windows_firewall_peer_rule.h"
#include "app/windows_restart.h"
#include "app/windows_session_end.h"
#include <QDialogButtonBox>
#include <QFrame>
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string_view>
#include "update/update_paths.h"
#include "update/component_update_service.h"
#include "update/mining_update_resume.h"
#include "app/mining_at_opening.h"
#include "update/mining_requested_marker.h"
#include "mining/cpu_normal_resources.h"
#include "ui/mining_frame_selection.h"
#include "mining/network_controller_recovery.h"
#include "mining/worker_control_arguments.h"
#include "mining/network_control_phase.h"
#include <QElapsedTimer>
#include "ui/vanity_view.h"
#include "ui/miner_page.h"
#include "ui/social_view.h"
#include "ui/social_link_network.h"
#include "ui/social_leaderboard_table.h"
#include <cmath>
#include "ui/social_access_session.h"
#include "ui/social_remote_access_signer.h"
#include "ui/social_display_session.h"
#include "social/social_configured_mining_identity.h"
#include "ui/social_remote_name_signer.h"
#include "social/social_core_service.h"
#include "social/social_leaderboard.h"
#include "ui/mining_canvas.h"
#include "ui/public_profile_button.h"
#include "ui/public_profile_control.h"
#include "ui/mining_results_view.h"
#include "ui/mining_ticket_progress.h"
#include "ui/mining_own_miners.h"
#include "ui/mining_worker_close_guard.h"
#include "ui/mining_audit_close.h"
#include "ui/mining_worker_close_attempt.h"
#include "ui/mining_update_abort_resume.h"
#include "ui/record_submission_view.h"
#include "ui/dialog_style.h"
#include "ui/diagnostic_capture_view.h"
#include "ui/mining_attention_status.h"
#include "ui/mining_startup_status.h"
#include "ui/mining_control_binding.h"
#include "ui/mining_process_diagnostics.h"
#include "ui/diagnostic_doctor_view.h"
#include "ui/diagnostic_timeline_view.h"
#include <QDesktopServices>
#include <QUrl>
#include "ui/startup_window.h"
#include <QSplitter>
#include <QProcess>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QUuid>
#include "ui/catalog_layer.h"
#include "ui/render/mining_layout.h"
#include "ui/render/window_screen_fit.h"
#include "ui/render/horizon_native_frame.h"
#include "ui/render/horizon_primary_navigation.h"
#include "ui/render/horizon_notification_dot.h"
#include "ui/render/primary_tab_light.h"
#include "ui/archive_browser.h"
#include "ui/wallet_core_view.h"
#include "ui/block_explorer_view.h"
#include "ui/wallet_contacts.h"
#include "ui/network_footer_storage.h"
#include "wallet/core_block_source.h"
#include "wallet/core_link_state.h"
#include "wallet/disclosed_reports.h"
#include "wallet/runtime_paths.h"
#include "ui/component_status_strip.h"
#include "ui/community_view.h"
#include "ui/network_work_view.h"
#include "ui/node_presence.h"
#include "ui/tab_keys.h"
#include "ui/chain_catch_up.h"
#include "ui/restart_node_button.h"
#include "ui/remembered_work_page.h"
#include "ui/audit_animation_view.h"
#include "ui/audit_explorer_view.h"
#include "ui/network_metrics_view.h"
#include "ui/network_power_feed.h"
#include "ui/engine_tools_view.h"
#include "ui/benchmark_cpu_page.h"
#include "ui/verification_receipt_view.h"
#include "ui/local_source_proof_presentation.h"
#include "verification/local_validator_pins.h"
#include "verification/source_proof_runtime.h"
#include "booking/booking_model.h"
#include "mining/native_bridge.h"
#include "mining/cpu_inventory_monitor.h"
#include "engine/local_runtime_client.h"
#include "mining/cpu_fleet.h"
#include "mining/cpu_audit_broker.h"
#include "mining/source_age.h"
#include "mining/gap_rate_window.h"
#include "mining/application_mining_close.h"
#include "mining/application_mining_start.h"
#ifdef _WIN32
#include "mining/native_application_runtime.h"
#include "mining/native_hardware_monitor.h"
#endif
#include "ui/render/mining_status_button.h"
#include "ui/render/horizon_coin_navigation.h"
#include "ui/render/horizon_graph_controls.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QMouseEvent>
#include <QMainWindow>
#include <QScreen>
#include <QTabWidget>
#include <QTabBar>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include "ui/range_calendar.h"
#include "ui/horizon_tray.h"
#include "app/home_feed.h"
#include "ui/home_summary.h"
#include "ui/home_view.h"
#include "ui/local_page.h"
#include "ui/wallet_account_panel.h"
#include <QSpinBox>
#include <QFormLayout>
#include <QTableWidget>
#include <QHeaderView>
#include <QPushButton>
#include <QToolButton>
#include <QCheckBox>
#include <QMessageBox>
#include <QFile>
#include <QSaveFile>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <stdexcept>
#include <QDateTime>
#include <QJsonDocument>
#include <iostream>
#include <QJsonArray>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QTimer>
#include <QIcon>
#include <QDialog>
#include <QMenu>
#include <QStackedWidget>
#include <QButtonGroup>
#include <QLocalServer>
#include <QLocalSocket>
#ifdef _WIN32
#include <windows.h>
#include <shobjidl.h>
#endif

// One card's mining view: the packet the rail, the cloud and the tables read. The attached card and (voie B,
// lot 144) every other card of this computer build it with this same code.
static QJsonObject miningViewPacket(const QJsonObject& observed,const QJsonObject& report,
                                    const pgn::ui::HorizonLightMiningPresentation& view,
                                    const pgn::app::HorizonLightWorker& worker,const QString& deviceId,
                                    const QString& message,const QString& streamId,qint64 sequence){
    const auto phase=observed.value("phase").toString();
    const bool audit=observed.value("work_role")=="audit";
    const bool retained=phase=="computed"||phase=="staged";
    const bool active=view.active()&&phase=="computing"&&!observed.value("sample_stale").toBool();
    auto packet=observed;
    packet.insert("schema","PGN_HORIZON_MINING_VIEW_V1");
    const auto number=observed.value("ticket_number").toString();
    packet.insert("title",number.isEmpty()?QString("Network ticket"):QString("Ticket %1").arg(number));
    packet.insert("stream_id",streamId);
    packet.insert("local_sequence",sequence);
    packet.insert("compute_epoch",view.epoch());
    packet.insert("source_device",deviceId);
    packet.insert("phase",worker.stopping()?QString("Stopping"):worker.preparing()?QString("Preparing this node"):
        worker.restarting()?QString("Restarting"):worker.reconnecting()?QString("Reconnecting"):retained?QString("Report ready"):
        active?QString("Searching"):view.active()?(phase=="computing"?QString("Waiting for current telemetry"):QString("Starting")):
        message.contains("needs attention",Qt::CaseInsensitive)?QString("Needs attention"):
        (!worker.requested()||phase=="computing")?QString("Paused"):QString("Waiting for a ticket"));
    packet.insert("message",message);
    packet.insert("computer_offline",pgn::ui::miningMessageIsProblem(message)&&pgn::app::computerOffline());
    if(!observed.isEmpty()){
     const auto start=pgn::wallet::atlasInteger(observed.value("start"));
     if(start>0)packet.insert("bits",int(boost::multiprecision::msb(start))+1);
    }
    const auto data=observed.value("result_scope").toObject();
    const auto statistics=data.value("statistics").toObject();
    if(!data.isEmpty()){
     packet.insert("scopes",QJsonObject{{"ticket",data}});
     if(!audit)packet.insert("record_pairs",data.value("best"));
     packet.insert("validation_state",audit?"Audit computation; network acceptance remains separate":
                   "Observed by GPU · independent verification pending");
     const auto bins=statistics.value("threshold_counts").toObject();
     int minimum=0;
     for(auto it=bins.begin();it!=bins.end();++it){
      bool valid=false;
      const auto value=it.key().toInt(&valid);
      if(valid&&value>0&&(!minimum||value<minimum))minimum=value;
     }
     if(minimum)packet.insert("minimum_gap",minimum);
    }
    if(!report.isEmpty()){
     if(data.isEmpty()){
      packet.insert("scopes",QJsonObject{{"ticket",report}});
      packet.insert("record_pairs",report.value("best"));
     }
     packet.insert("target_merit",report.value("target_merit"));
     packet.insert("positions",report.value("positions"));
     packet.insert("positions_total",report.value("positions"));
     packet.insert("validation_state",phase=="staged"?"Report received by gateway · independent verification separate":
                                                "Computed locally · independent verification separate");
    }
    if(!audit&&retained&&!observed.value("completed_compute_time_ns").toString().isEmpty())
     packet.insert("completed_search_timing",QJsonObject{{"schema","PGN_COMPLETE_SEARCH_TIMING_V1"},
       {"ticket_id",observed.value("ticket_id")},{"active_time_ns",observed.value("completed_compute_time_ns")}});
    return packet;
}

static void observeMiningGaps(FrontierTelemetrySnapshot& lane,pgn::mining::GapRateWindow& window,
                              bool active,const QJsonObject& statistics){
 const auto count=statistics.value("count_total").toInteger(-1);
 if(count>=0){
  lane.cumulativeGapCandidates=QString::number(count);
  lane.raw.insert("pgn_cumulative_processed_gaps",lane.cumulativeGapCandidates);
 }
 bool positionOk=false,timeOk=false;
 const auto positions=lane.rowsCompleted.toULongLong(&positionOk);
 const auto computeNs=lane.raw.value("pgn_source_time_ns").toString().toULongLong(&timeOk);
 const auto mean=window.observe(lane.runId.toStdString(),active&&!lane.stale&&positionOk&&timeOk&&count>=0,
                               computeNs,positions,quint64(std::max(qint64(0),count)));
 if(!mean)return;
 lane.gapPairsTestedPerSecond=mean->perSecond;
 lane.raw.insert("pgn_processed_gaps_per_second",mean->perSecond);
 lane.raw.insert("pgn_retained_gaps_per_second",mean->perSecond);
 lane.raw.insert("pgn_retained_gaps_per_billion_positions",mean->perBillionPositions);
 lane.raw.insert("pgn_gap_window_positions_per_second",mean->positionsPerSecond);
 const auto span=QString::number(mean->spanNs);
 lane.raw.insert("pgn_gap_window_ns",span);
 lane.raw.insert("pgn_source_interval_ns",span);
}

struct HorizonRestart {
 QString program;
 QStringList arguments;
 QString workingDirectory;
};

// The restarted Horizon must not be ended with this one (horizon_child_job.h).
static bool openHorizonAgain(int status,const std::optional<HorizonRestart>& restart) {
 return status!=0||!restart||pgn::app::startDetachedOutsideHorizonJob(restart->program,restart->arguments,restart->workingDirectory);
}
static int runHorizon(int argc,char** argv,std::optional<HorizonRestart>& restart) {
 // Owned-process lifecycle endpoint. Normal close preserves the user's STOP
 // contract; developer maintenance is a DISTINCT observer-only drain, never
 // an implicit normal Close/Quit interception during UI replacement.
 const auto ownedVerb=argc>1?QString::fromLocal8Bit(argv[1]):QString{};
 if(ownedVerb=="--build-network"){
  if(argc!=2)return 2;
  const QJsonObject network{{"gold_testnet_genesis",QStringLiteral(PGN_GOLD_TESTNET_GENESIS)}};
  QFile out;if(!out.open(stdout,QIODevice::WriteOnly))return 7;
  out.write(QJsonDocument(network).toJson(QJsonDocument::Compact)+"\n");return 0;
 }
 const bool ownedArgument=QStringList{"--show-owned","--start-owned","--stop-owned"}.contains(ownedVerb);
 const bool ownedSimple=QStringList{"--close-owned","--update-close-owned","--maintenance-close-owned","--inspect-owned","--audit-graph-owned","--audit-values-owned"}.contains(ownedVerb);
 if(ownedArgument||ownedSimple){
  // Malformed control commands must not fall through into a normal GUI launch.
  if(argc!=(ownedArgument?4:3))return 2;
  // IPC clients need no GUI/platform plugin. This is still the same program;
  // only the actual window owner initializes QApplication below.
  QCoreApplication app(argc,argv);
  bool ok=false;const auto pid=QString::fromLocal8Bit(argv[2]).toLongLong(&ok);if(!ok||pid<=0)return 2;
  const bool start=QString::fromLocal8Bit(argv[1])=="--start-owned";
  const bool stop=QString::fromLocal8Bit(argv[1])=="--stop-owned";
  const bool maintenance=QString::fromLocal8Bit(argv[1])=="--maintenance-close-owned";
  const bool updateClose=QString::fromLocal8Bit(argv[1])=="--update-close-owned";
  if(start||stop){const auto id=QString::fromLocal8Bit(argv[3]);const QUuid parsed(id);if(parsed.isNull()||parsed.toString(QUuid::WithoutBraces)!=id)return 2;}
  QLocalSocket socket;socket.connectToServer("pgn-horizon-"+QString::number(pid));
  if(!socket.waitForConnected(2000))return 3;
  const bool inspect=QString::fromLocal8Bit(argv[1])=="--inspect-owned";
  const bool audit=QString::fromLocal8Bit(argv[1])=="--audit-graph-owned";
  const bool valuesAudit=QString::fromLocal8Bit(argv[1])=="--audit-values-owned";
  const bool show=QString::fromLocal8Bit(argv[1])=="--show-owned";
  const QByteArray command=(start||stop)?QByteArray(start?"start:":"stop:")+QByteArray(argv[3])+"\n":show?QByteArray("show:")+QByteArray(argv[3])+"\n":maintenance?QByteArray("maintenance_close\n"):updateClose?QByteArray("update_close\n"):valuesAudit?QByteArray("audit_values\n"):audit?QByteArray("audit_graph\n"):inspect?QByteArray("inspect\n"):QByteArray("close\n");
  if(command.size()>63)return 2;socket.write(command);socket.flush();if(!socket.waitForReadyRead((start||stop)?15000:(audit||valuesAudit)?8000:2000))return 4;
  auto response=socket.readAll();
  while(!response.endsWith('\n')&&response.size()<131072){if(!socket.waitForReadyRead(2000))return 4;response+=socket.readAll();}
  if(inspect||audit||valuesAudit||show||start||stop||maintenance||updateClose){QFile out;if(!out.open(stdout,QIODevice::WriteOnly))return 7;out.write(response);return response.startsWith('{')?0:5;}
  return response.startsWith("closing")?0:5;
 }
#ifdef _WIN32
 SetCurrentProcessExplicitAppUserModelID(L"PGN.Horizon.Desktop");
#endif
 pgn::ui::AuditAnimationView::registerLocalRenderer();
 pgn::app::HorizonApplication app(argc,argv);
 // Released just before the application object, once all that follows is closed: 20 s later the process ends anyway.
 pgn::app::ExitGuard exitGuard(std::chrono::seconds(20),[&restart](int status){openHorizonAgain(status,restart);});
 app.installEventFilter(new pgn::ui::ClickFocus(&app));
 auto* frames=new HorizonNativeFrameTheme(&app);frames->opening=&pgn::ui::dressQuestion;
 QCoreApplication::setOrganizationName("PGN");QCoreApplication::setApplicationName("PGN Horizon");
 // Settings live in an ini file in the Horizon home, not in the
 // registry or ~/.config. Before the first QSettings below.
 if(const auto settingsError=pgn::app::installHorizonSettings();!settingsError.isEmpty())std::cerr<<settingsError.toStdString()<<"\n";
 QApplication::setWindowIcon(QIcon(":/frontier/app-icon.png"));
 pgn::ui::StartupWindow startupWindow(app.arguments().contains("--start-minimized"));
 QElapsedTimer startupElapsed;startupElapsed.start();
 QJsonArray startupHistory;
 const auto markStartup=[&](int stage,const QString& label){
  startupHistory.append(QJsonObject{{"stage",stage},{"message",label},{"elapsed_ms",startupElapsed.elapsed()},
   {"observed_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}});
  startupWindow.step(stage,label);
 };
 markStartup(1,"Reading configuration");app.processEvents(QEventLoop::ExcludeUserInputEvents);
  QWidget* inspectCanvas=nullptr;QWidget* inspectArchive=nullptr;QWidget* inspectWallet=nullptr;QWidget* inspectEngineConfiguration=nullptr;QWidget* inspectRecords=nullptr;
 QLabel* inspectRuntimeStatus=nullptr;
 std::function<QJsonObject(const QString&)> showOwned;
 std::function<QJsonObject(const QString&)> startOwned,stopOwned;
 std::function<QJsonObject()> maintenanceOwned,updateOwned;
 std::function<QJsonArray()> captureMiningUpdate;
 std::function<void()> closeOwned;
 auto pendingUpdateResume=std::make_shared<QJsonArray>();
 QLocalServer lifecycle;lifecycle.setSocketOptions(QLocalServer::UserAccessOption);
 struct OwnedIpcAudit {unsigned events{};qsizetype bytes{};quint64 connections{};} ownedIpcAudit;
 const bool ownedIpcTiming=app.arguments().contains("--native-timing-audit");
 const auto traceOwnedIpc=[&](const char* stage,quint64 connection,QLocalSocket* socket){
  if(!ownedIpcTiming||ownedIpcAudit.events>=32)return;
  const QJsonObject event{{"type","owned_ipc_timing"},{"stage",QString::fromLatin1(stage)},
   {"connection",QString::number(connection)},{"pid",QCoreApplication::applicationPid()},
   {"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
   {"available_bytes",socket->bytesAvailable()},{"complete_line",socket->canReadLine()}};
  const auto line=QJsonDocument(event).toJson(QJsonDocument::Compact);
  if(ownedIpcAudit.bytes+line.size()+1>4096)return;
  ++ownedIpcAudit.events;ownedIpcAudit.bytes+=line.size()+1;
  std::cout<<line.constData()<<std::endl;
 };
 QObject::connect(&lifecycle,&QLocalServer::newConnection,&app,[&]{
  // Windows may accept synchronously inside listen(). Register first and
  // drain the whole pending queue, not one stale peer per later signal.
  while(lifecycle.hasPendingConnections()){
  auto* socket=lifecycle.nextPendingConnection();
  if(!socket)break;const auto connection=++ownedIpcAudit.connections;
  traceOwnedIpc("accepted",connection,socket);
  const auto readOwnedCommand=[&,socket,connection]{
   if(!socket->canReadLine()){traceOwnedIpc("partial",connection,socket);return;}
   traceOwnedIpc("command",connection,socket);
   const auto command=socket->readLine(64);
   if(command=="maintenance_close\n"&&maintenanceOwned){
    const auto response=maintenanceOwned();socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact)+"\n");socket->flush();
   }else if(command=="update_close\n"&&updateOwned){
    socket->write(QJsonDocument(updateOwned()).toJson(QJsonDocument::Compact)+"\n");socket->flush();
   }else if(command=="close\n"){
    if(!closeOwned){socket->write("not-ready\n");socket->flush();return;}
    socket->write("closing\n");socket->flush();QTimer::singleShot(50,&app,[&closeOwned]{if(closeOwned)closeOwned();});
   }else if(command.startsWith("start:")||command.startsWith("stop:")){
    const bool start=command.startsWith("start:");const auto id=QString::fromUtf8(command.mid(start?6:5)).trimmed();const QUuid parsed(id);
    const auto& action=start?startOwned:stopOwned;
    const auto result=parsed.isNull()||parsed.toString(QUuid::WithoutBraces)!=id
        ?QJsonObject{{"request_delivered",false},{"error","Canonical request UUID required"}}
        :!action?QJsonObject{{"request_delivered",false},{"error","Mining controller is not ready"}}:action(id);
    socket->write(QJsonDocument(result).toJson(QJsonDocument::Compact)+"\n");socket->flush();
   }else if(command.startsWith("show:")&&showOwned){
    const auto result=showOwned(QString::fromUtf8(command.mid(5)).trimmed());socket->write(QJsonDocument(result).toJson(QJsonDocument::Compact)+"\n");socket->flush();
   }else if(command=="audit_values\n"&&inspectCanvas){
    if(inspectCanvas->property("pgn_values_audit_enabled").toBool()){socket->disconnectFromServer();return;}
    inspectCanvas->setProperty("pgn_values_audit_enabled",true);
    auto* sampling=new QTimer(socket);sampling->setInterval(250);
    const auto started=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QObject::connect(sampling,&QTimer::timeout,socket,[socket,inspectCanvas,sampling,started,frames=QJsonArray{}]()mutable{
     const auto image=inspectCanvas->grab().toImage();const auto dpr=image.devicePixelRatio();QJsonArray values;
     for(const auto entry:inspectCanvas->property("pgn_values_audit_rects").toJsonArray()){
      auto row=entry.toObject();const auto pixels=image.copy(QRect(qRound(row["x"].toDouble()*dpr),qRound(row["y"].toDouble()*dpr),qRound(row["w"].toDouble()*dpr),qRound(row["h"].toDouble()*dpr)));
      row.remove("x");row.remove("y");row.remove("w");row.remove("h");
      row.insert("pixel_sha256",QString::fromLatin1(QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(pixels.constBits()),pixels.sizeInBytes()),QCryptographicHash::Sha256).toHex()));values.append(row);
     }
     frames.append(QJsonObject{{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"values",values},
      {"run",QJsonValue::fromVariant(inspectCanvas->property("pgn_booking_run"))},{"source_utc",QJsonValue::fromVariant(inspectCanvas->property("pgn_raw_source_utc"))}});
     if(frames.size()<24)return;
     sampling->stop();inspectCanvas->setProperty("pgn_values_audit_enabled",false);
     const QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},{"started_utc",started},{"frames",frames}};
     socket->write(QJsonDocument(receipt).toJson(QJsonDocument::Compact)+"\n");socket->flush();sampling->deleteLater();
    });
    QObject::connect(socket,&QLocalSocket::disconnected,inspectCanvas,[inspectCanvas]{inspectCanvas->setProperty("pgn_values_audit_enabled",false);});sampling->start();
   }else if(command=="audit_graph\n"&&inspectCanvas){
    if(inspectCanvas->property("pgn_graph_audit_enabled").toBool()){socket->disconnectFromServer();return;}
    inspectCanvas->setProperty("pgn_graph_audit_frames",QJsonArray{});
    inspectCanvas->setProperty("pgn_graph_audit_enabled",true);
    const auto started=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QTimer::singleShot(6000,socket,[socket,inspectCanvas,started]{
     inspectCanvas->setProperty("pgn_graph_audit_enabled",false);
     const QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},{"started_utc",started},
      {"finished_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
      {"frames",inspectCanvas->property("pgn_graph_audit_frames").toJsonArray()}};
     socket->write(QJsonDocument(receipt).toJson(QJsonDocument::Compact)+"\n");socket->flush();
     inspectCanvas->setProperty("pgn_graph_audit_frames",QJsonArray{});
    });
   }else if(command=="inspect\n"&&inspectCanvas){
    inspectCanvas->setProperty("pgn_card_layout_audit",true);inspectCanvas->repaint();inspectCanvas->setProperty("pgn_card_layout_audit",false);
    QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                        {"window_minimized",inspectCanvas->window()->isMinimized()},
                        {"window_visible",inspectCanvas->window()->isVisible()},{"window_icon_available",!inspectCanvas->window()->windowIcon().isNull()},{"taskbar_app_id","PGN.Horizon.Desktop"}};
    if(auto* results=inspectCanvas->window()->findChild<QWidget*>("pgn-mining-results")){
     QJsonArray tables;for(const auto* name:{"pgn-results-best","pgn-results-recent","pgn-results-gap-statistics","pgn-results-merit-statistics"})if(auto* table=results->findChild<QTableWidget*>(name)){int pixels=0;for(int i=0;i<table->rowCount();++i)pixels+=table->rowHeight(i);int columns=0;for(int i=0;i<table->columnCount();++i)columns+=table->columnWidth(i);tables.append(QJsonObject{{"name",name},{"rows",table->rowCount()},{"viewport_height",table->viewport()->height()},{"row_pixels",pixels},{"viewport_width",table->viewport()->width()},{"column_pixels",columns}});}receipt.insert("responsive_tables",tables);receipt.insert("auto_rows",results->property("pgn_results_fitted_rows").toInt());
    }
    if(auto* rail=inspectCanvas->window()->findChild<QWidget*>("pgn-ticket-progress-rail")){receipt.insert("ticket_progress",QJsonValue::fromVariant(rail->property("pgn_ticket_progress_fraction")));receipt.insert("ticket_animation_active",rail->property("pgn_ticket_animation_active").toBool());receipt.insert("ticket_animation_phase",QJsonValue::fromVariant(rail->property("pgn_ticket_animation_phase")));for(const auto* name:{"pgn_ticket_flow_received","pgn_ticket_flow_coalesced","pgn_ticket_animation_paint_ns","pgn_ticket_animation_paint_max_ns","pgn_ticket_collection_size","pgn_ticket_collection_departing","pgn_ticket_deliveries","pgn_ticket_landing_error"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(rail->property(name)));}
    if(auto* work=inspectCanvas->window()->findChild<QWidget*>("pgn-network-work-explorer"))receipt.insert("selected_ticket_evidence",work->property("pgn_selected_ticket_evidence").toJsonObject());
    if(auto* animation=inspectCanvas->window()->findChild<QWidget*>("pgn-network-audit-animation")){
     QJsonArray surfaces;auto objects=animation->findChildren<QObject*>();objects.prepend(animation);
     for(const auto* object:objects){QJsonObject state;for(const auto& name:object->dynamicPropertyNames())if(name.startsWith("pgn_audit"))state.insert(QString::fromLatin1(name),QJsonValue::fromVariant(object->property(name.constData())));if(!state.isEmpty()){state.insert("object",object->objectName());surfaces.append(state);}}
     receipt.insert("audit_animation",surfaces);
    }
    if(auto* explorer=inspectCanvas->window()->findChild<QWidget*>("pgn-block-explorer"))receipt.insert("selected_explorer_block",explorer->property("pgn_explorer_selected_block").toJsonObject());
    const auto frame=inspectCanvas->window()->frameGeometry();
    const auto screen=inspectCanvas->window()->screen();
    if(screen){const auto available=screen->availableGeometry();
     receipt.insert("window_frame_fits_available_screen",available.contains(frame));
     receipt.insert("window_frame",QJsonArray{frame.x(),frame.y(),frame.width(),frame.height()});
     receipt.insert("window_available_screen",QJsonArray{available.x(),available.y(),available.width(),available.height()});}
    for(const auto* name:{"pgn_hardware_observed_utc","pgn_hardware_devices","pgn_hardware_stale","pgn_responsive_layout","pgn_relay_program","pgn_relay_runtime_source","pgn_relay_error","pgn_paint_ns","pgn_dashboard_ns","pgn_plot_ns","pgn_plot_cache_hit","pgn_search_space_ns","pgn_live_miner_ns","pgn_archive_pairs","pgn_graph_history_points","pgn_graph_current_points","pgn_imported_visible_points","pgn_imported_render_ns","pgn_imported_busy","pgn_imported_error","pgn_reservation_segments","pgn_booking_run","pgn_booking_positions","pgn_booking_start","pgn_booking_end","pgn_booking_observed_utc","pgn_rich_cache_points","pgn_native_visible_points","pgn_native_render_ns","pgn_native_rows_read","pgn_native_incremental","pgn_native_cache_hits","pgn_native_cache_frames","pgn_native_cache_bytes","pgn_native_loading","pgn_native_error","pgn_raw_age_lower_bound_ns","pgn_raw_source_utc"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    for(const auto* name:{"pgn_display_rate_caption","pgn_display_rate_span_ns","pgn_display_positions_per_second","pgn_display_tests_per_second","pgn_display_gaps_per_second","pgn_total_only_mean","pgn_run_elapsed_seconds","pgn_full_block_seconds","pgn_central_metric_rectangles","pgn_central_footer_rectangle","pgn_block_eta_seconds","pgn_block_eta_window_seconds","pgn_block_eta_caption","pgn_cpu_audit_enabled","pgn_local_source_proof","pgn_live_verifier_state","pgn_execution_footer"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    receipt.insert("card_layout",inspectCanvas->property("pgn_card_layout").toJsonArray());
    if(auto* tab=inspectCanvas->window()->findChild<QPushButton*>("pgn-primary-mining-tab"))receipt.insert("pgn_tab_device_states",QJsonValue::fromVariant(tab->property("miningCardStates")));
    receipt.insert("cpu_controllers",inspectCanvas->property("pgn_cpu_controller_states").toJsonObject());
    receipt.insert("cpu_normal_frame",inspectCanvas->property("pgn_cpu_normal_frame").toJsonObject());
    receipt.insert("cpu_normal_preparation",inspectCanvas->property("pgn_cpu_normal_preparation").toString());
    receipt.insert("mining_control",pgn::ui::diagnosticMiningStartup(inspectCanvas));
    {const auto packet=inspectCanvas->property("pgn_network_ticket_frame").toJsonObject();receipt.insert("mining_cycle_evidence",QJsonObject{{"ticket_id",packet.value("ticket_id")},{"request_id",packet.value("request_id")},{"work_role",packet.value("work_role")},{"audit_service",packet.value("audit_service")}});}
    if(auto* capture=inspectCanvas->window()->findChild<QWidget*>("pgn-test-diagnostics"))receipt.insert("diagnostic_capture",QJsonObject{{"samples",capture->property("pgn_capture_samples").toInt()},{"bytes",capture->property("pgn_capture_bytes").toInt()},{"saved",QJsonValue::fromVariant(capture->property("pgn_capture_saved"))},{"status",capture->property("pgn_capture_status").toString()}});
    // Step 8 of the diagnostic study: the reset sits alone in the danger zone; and what the Health page says.
    if(auto* reset=inspectCanvas->window()->findChild<QWidget*>("pgn-diagnostics-reset-horizon"))receipt.insert("reset_in_danger_zone",reset->parentWidget()&&reset->parentWidget()->objectName()=="pgn-diagnostics-danger");
    if(auto* doctor=inspectCanvas->window()->findChild<QWidget*>("pgn-doctor"))receipt.insert("diagnostic_health",QJsonObject{{"tone",doctor->property("pgn_doctor_tone").toString()},{"title",doctor->property("pgn_doctor_title").toString()},{"problems",doctor->property("pgn_doctor_problems").toInt()}});
    if(auto* summary=inspectCanvas->window()->findChild<QWidget*>("pgn-session-statistics"))receipt.insert("mining_network_summary",summary->property("pgn_network_summary").toJsonObject());
    for(const auto* name:{"pgn_cpu_validation_result","pgn_cpu_validation_result_saved","pgn_cpu_audit_network_status","pgn_worker_stream_state","pgn_worker_stream_pid","pgn_worker_reconnect_count","pgn_network_desired_on","pgn_worker_stream_bytes","pgn_worker_stream_packets","pgn_worker_stream_phase","pgn_worker_stream_notice","pgn_worker_stream_error","pgn_total_expanded","pgn_total_gpu_state","pgn_total_cpu_state","pgn_cpu_inventory_error","pgn_cpu_card_metrics","pgn_cpu_footer_geometry","pgn_gauge_label_rects","pgn_cpu_memory_pages","pgn_cpu_control_devices"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    if(inspectRuntimeStatus)receipt.insert("pgn_runtime_status",inspectRuntimeStatus->text());
    for(const auto* name:{"pgn_native_runtime_started","pgn_native_inventory_type","pgn_native_inventory_accepted","pgn_native_inventory_error","pgn_native_inventory_lineage","pgn_native_hardware_availability","pgn_native_hardware_notice","pgn_native_source_attempt","pgn_application_close_ready","pgn_application_close_status","pgn_application_start_status","pgn_native_timing_events","pgn_native_timing_bytes","pgn_native_timing_dropped"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    for(const auto* name:{"pgn_independent_verification_receipt","pgn_independent_verification_error","pgn_native_display_revision","pgn_native_target_revision","pgn_native_frame_caption","pgn_native_display_min_x","pgn_native_display_max_x","pgn_native_display_min_y","pgn_native_display_max_y","pgn_graph_x_ticks","pgn_graph_y_ticks"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    for(const auto* name:{"pgn_catalog_total_points","pgn_catalog_time_points","pgn_catalog_undated_points","pgn_native_history_caption","pgn_requested_graph_axis"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    if(inspectArchive)for(const auto* name:{"pgn_archive_native_rows","pgn_archive_native_total","pgn_archive_native_origins"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectArchive->property(name)));
     if(auto* results=inspectCanvas->window()->findChild<QWidget*>("pgn-mining-results"))for(const auto* name:{"pgn_results_points","pgn_results_runs","pgn_results_best_rows","pgn_results_recent_rows","pgn_results_scope","pgn_results_loading","pgn_results_error","pgn_visible_best"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(results->property(name)));
     if(auto* summary=inspectCanvas->window()->findChild<QWidget*>("pgn-session-statistics"))for(const auto* name:{"pgn_ticket_productivity","pgn_productivity_regions","pgn_summary_scope","pgn_summary_range_regions"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(summary->property(name)));
     if(auto* network=inspectCanvas->window()->findChild<QLabel*>("pgn-global-network-status"))receipt.insert("pgn_global_network_status",network->text());
    const auto* appWindow=inspectCanvas->window();
    if(const auto* walletTab=appWindow->findChild<QPushButton*>("pgn-primary-wallet-tab")){
     receipt.insert("pgn_wallet_connection_indicator",!walletTab->icon().isNull());
     receipt.insert("pgn_wallet_connection_online",walletTab->property("pgn_core_online").toBool());
    }
    receipt.insert("pgn_startup_role",appWindow->property("pgn_startup_role").toString());
    receipt.insert("pgn_gold_gateway_state",appWindow->property("pgn_gold_gateway_state").toString());
    // Tab 02: where its last page came from (this node's gateway or the Core's own view) and why.
    receipt.insert("pgn_work_page_source",appWindow->property("pgn_work_page_source").toString());
    receipt.insert("pgn_work_page_reason",appWindow->property("pgn_work_page_reason").toString());
    receipt.insert("pgn_light_worker_phase",inspectCanvas->property("pgn_worker_stream_phase").toString());
    if(const auto* footer=appWindow->findChild<QWidget*>("pgn-component-status-strip"))
     receipt.insert("pgn_component_footer_buttons",footer->findChildren<QToolButton*>().size());
     if(auto* notice=inspectCanvas->window()->findChild<QLabel*>("pgn-update-startup-notice")){
      receipt.insert("pgn_update_startup_notice",notice->text());
      receipt.insert("pgn_update_startup_notice_visible",notice->isVisible());
     }
     receipt.insert("pgn_update_shutdown_error",inspectCanvas->window()->property("pgn_update_shutdown_error").toString());
     for(const auto* name:{"pgn_native_small_icon","pgn_native_large_icon","pgn_update_resume_error"})receipt.insert(name,QJsonValue::fromVariant(inspectCanvas->window()->property(name)));
     receipt.insert("pgn_update_resume_pending",QJsonValue::fromVariant(inspectCanvas->property("pgn_update_resume_pending")));
     for(const auto* name:{"pgn_update_application_root","pgn_update_data_root","pgn_update_core_runtime_directory","pgn_update_genesis","pgn_update_explicit_root","pgn_horizon_home","pgn_migration_state","pgn_migration_message","pgn_child_job","pgn_reset_state","pgn_reset_message"})receipt.insert(name,QJsonValue::fromVariant(inspectCanvas->window()->property(name)));
    for(const auto* name:{"pgn_wallet_connected","pgn_wallet_height","pgn_wallet_genesis","pgn_wallet_observed_utc"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectCanvas->property(name)));
    if(inspectWallet)for(const auto* name:{"pgn_core_link_state","pgn_core_link_detail","pgn_core_link_transitions","pgn_wallet_frontend_loaded","pgn_wallet_frontend_error","pgn_wallet_genuine_page_count","pgn_wallet_embedded","pgn_wallet_embedded_pid","pgn_network_block_rows","pgn_network_leases","pgn_network_height","pgn_network_selected_transactions","pgn_network_ticket_width"})
     receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectWallet->property(name)));
    if(inspectWallet){
     const auto* account=inspectWallet->objectName()=="pgn-wallet-account"?inspectWallet:
          inspectWallet->findChild<QWidget*>("pgn-wallet-account");
     if(account)for(const auto* name:{"pgn_wallet_account_provider","pgn_wallet_account_observed",
                                      "pgn_wallet_protected_address_fingerprint"})
      receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(account->property(name)));
     // Older installed updaters grant a bounded grace period for a verified
     // -28 reported as rpc_unavailable. Keep that wire state for those clients.
     const bool coreWarmingUp=receipt.value("pgn_core_link_state")=="warming_up";
     receipt.insert("pgn_core_warming_up",coreWarmingUp);
     if(coreWarmingUp)receipt.insert("pgn_core_link_state","rpc_unavailable");
     const auto* history=inspectWallet->findChild<QWidget*>("pgn-network-metrics-overview");
     if(history){auto source=history->property("pgn_network_metrics_snapshot").toJsonObject();const auto points=source.take("points").toArray();receipt.insert("pgn_network_metrics_summary",source);receipt.insert("pgn_network_metrics_points",points.size());receipt.insert("pgn_network_metrics_last",points.isEmpty()?QJsonObject{}:points.last().toObject());receipt.insert("pgn_network_metrics_error",history->property("pgn_network_metrics_error").toString());if(const auto* chart=history->findChild<QWidget*>("pgn-wallet-network-chart")){
      for(const auto* key:{"pgn_merit_plot_bounds","pgn_rate_plot_bounds"}){
       auto bounds=chart->property(key).toList();
       // The diagnostic receipt has always expressed Unix time in seconds.
       if(bounds.size()==4){
        bounds[0]=bounds[0].toDouble()/1000.;
        bounds[1]=bounds[1].toDouble()/1000.;
       }
       receipt.insert(QString::fromLatin1(key),QJsonValue::fromVariant(bounds));
      }
     }}
     receipt.insert("pgn_wallet_difficulty_view_present",history!=nullptr);
     if(history)for(const auto* name:{"pgn_wallet_difficulty_points","pgn_wallet_difficulty_missing","pgn_wallet_difficulty_frame_points","pgn_wallet_difficulty_observed_utc","pgn_wallet_difficulty_source_error"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(history->property(name)));
    }
    if(inspectEngineConfiguration){
      if(inspectRecords){for(const auto* name:{"pgn_record_status_text","pgn_record_status_revision","pgn_record_check_busy","pgn_record_submission_count","pgn_record_submission_reference","pgn_record_submission_error","pgn_record_reference_update_error","pgn_record_reference_checked_utc","pgn_record_submissions_expanded"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectRecords->property(name)));
       receipt.insert("pgn_record_copy_line_present",inspectRecords->findChild<QPushButton*>("pgn-copy-record-line")!=nullptr);
       receipt.insert("pgn_record_panel_height",inspectRecords->height());if(const auto* check=inspectRecords->findChild<QPushButton*>("pgn-check-record-submissions"))receipt.insert("pgn_record_check_enabled",check->isEnabled());}
     for(const auto* name:{"pgn_engine_module_catalogue_loaded","pgn_engine_module_page_size","pgn_engine_module_selection_request_id"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(inspectEngineConfiguration->property(name)));
     if(const auto* label=inspectEngineConfiguration->findChild<QLabel*>("pgn-engine-module-status"))receipt.insert("pgn_engine_module_status",label->text());
    }
    socket->write(QJsonDocument(receipt).toJson(QJsonDocument::Compact)+"\n");socket->flush();
   }else socket->disconnectFromServer();
  };
  QObject::connect(socket,&QLocalSocket::readyRead,&app,readOwnedCommand);
  // readyRead is not replayed when acceptance already buffered a full line.
  // The socket context also cancels this queued drain if the peer disappears.
  if(socket->canReadLine())QTimer::singleShot(0,socket,readOwnedCommand);
  QObject::connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
  }
 });
 if(!lifecycle.listen("pgn-horizon-"+QString::number(QCoreApplication::applicationPid())))return 6;
 const auto applicationDirectory=QCoreApplication::applicationDirPath();
 const auto startupArguments=QCoreApplication::arguments();
 const bool explicitLegacyArgument=startupArguments.size()>1&&!startupArguments[1].startsWith("--");
 const bool separateLegacyArgument=explicitLegacyArgument&&pgn::app::isManagedHorizonCohort(applicationDirectory);
 const QString root=separateLegacyArgument?applicationDirectory:pgn::app::resolveHorizonApplicationRoot(startupArguments,applicationDirectory);
 const auto installedTemplate=pgn::wallet::readCoreBundleTemplate(root);
 const auto startup=pgn::app::resolveHorizonStartup(startupArguments,installedTemplate);
 const bool testnetMode=startup.testnet;
 const auto installedGenesis=installedTemplate?pgn::wallet::coreTemplateGenesis(*installedTemplate,testnetMode):QString{};
 const bool goldOnlyTestnet=testnetMode&&installedGenesis==QStringLiteral(PGN_GOLD_TESTNET_GENESIS);
 const auto updateState=pgn::update::updateStateDirectory(installedGenesis);
 markStartup(2,"Verifying the selected application components");
 const bool updateHealthcheck=startupArguments.contains("--update-healthcheck");
 const auto updateSelection=updateState.isEmpty()?pgn::app::SelectedCohort{}:pgn::app::selectedUpdateCohort(applicationDirectory,updateState+"/installation",testnetMode?"testnet":"main",installedGenesis,updateHealthcheck);
 if(!updateSelection.executable.isEmpty()){
  if(QProcess::startDetached(updateSelection.executable,startupArguments.mid(1),QFileInfo(updateSelection.executable).absolutePath()))return exitGuard.status(0);
  std::cerr<<"Selected update could not be launched; opening the previous client\n";
 }
 // This is the Horizon that stays. From here on, everything
 // it starts ends with it, even if it crashes (horizon_child_job.h).
 if(const auto jobError=pgn::app::bindChildrenToHorizon();!jobError.isEmpty())std::cerr<<jobError.toStdString()<<"\n";
 // First launch of Beta 70 copies the data that earlier
 // versions left elsewhere into the Horizon home, verifies it and switches.
 // Never during the updater's health check: it expects the previous paths.
 bool explicitLegacyRoot=explicitLegacyArgument,separateLegacyData=separateLegacyArgument;
 std::optional<pgn::app::HorizonMigrationOutcome> migration;
 {
  const auto legacyData=explicitLegacyArgument?QDir(pgn::app::cleanApplicationRoot(separateLegacyArgument?startupArguments[1]:root)).filePath("data"):QString{};
  const auto developerProfile=root+(testnetMode?"/data/testnet/ui-runtime":"/data/runtime");
  const bool developerDeployment=startup.developerLegacy||pgn::wallet::runtimeProfileMatches(developerProfile,installedGenesis,testnetMode);
  const auto journal=pgn::app::horizonStateRoot()+"/migration/"+installedGenesis+".json";
  if(pgn::app::horizonGenesis(installedGenesis)&&!developerDeployment&&!updateHealthcheck){
   // The previous Horizon must not be running on the old data meanwhile.
   std::optional<pgn::app::HorizonUiLease> oldLease;
   if(!legacyData.isEmpty()&&QFileInfo(legacyData).isDir())oldLease.emplace(legacyData+"/.horizon-ui-"+installedGenesis+".lock");
   const auto target=pgn::app::resolvedMutableDataRoot(root,installedGenesis,false,testnetMode);
   bool targetFree=true;
   if(QFileInfo::exists(target+"/.horizon-ui-"+installedGenesis+".lock")){
    pgn::app::HorizonUiLease probe(target+"/.horizon-ui-"+installedGenesis+".lock");targetFree=probe.owned();
   }
   if((!oldLease||oldLease->owned())&&targetFree){
    markStartup(2,"Moving your Horizon data into its PGN folder (first start of this version)");
    app.processEvents(QEventLoop::ExcludeUserInputEvents);
    pgn::app::HorizonMigrationRequest request;
    request.genesis=installedGenesis;request.testnet=testnetMode;
    request.oldDataRoot=legacyData;request.newDataRoot=target;
    request.oldProfileDir=pgn::wallet::legacyCoreRuntimeDirectory(root,testnetMode);
    request.newProfileDir=pgn::app::horizonCoreProfileDirectory(installedGenesis,testnetMode);
    request.chainTarget=pgn::app::horizonChainDirectory(installedGenesis);
    request.walletTarget=pgn::app::horizonWalletDirectory(installedGenesis);
    request.journal=journal;
    migration=pgn::app::runHorizonMigration(request);
    if(!migration->message.isEmpty())std::cerr<<"Horizon data move: "<<migration->message.toStdString()<<"\n";
   }
  }
  // Once the old explicit data folder was copied, a shortcut or the updater
  // that still names it opens the copy in the Horizon home instead.
  if(explicitLegacyArgument&&pgn::app::migratedFromDataRoot(journal,installedGenesis,legacyData)){explicitLegacyRoot=false;separateLegacyData=false;}
 }
 // A "Reset Horizon data" requested in the previous session runs
 // here, before the node or any engine starts. The wallet folder is kept.
 std::optional<pgn::app::HorizonResetRun> resetRun;
 if(!updateHealthcheck&&pgn::app::horizonResetPending(installedGenesis)){
  markStartup(2,"Resetting Horizon data (your wallet is kept)");
  app.processEvents(QEventLoop::ExcludeUserInputEvents);
  resetRun=pgn::app::runPendingHorizonReset(installedGenesis,pgn::wallet::coreRuntimeDirectory(root,testnetMode),pgn::app::extraCorpusDirectory());
  if(!resetRun->message.isEmpty())std::cerr<<resetRun->message.toStdString()<<"\n";
 }
 if(!pgn::app::bindMutableDataRoot(root,installedGenesis,explicitLegacyRoot,testnetMode,
                                  separateLegacyData?startupArguments[1]:QString{})){std::cerr<<"User-data path binding unavailable\n";return 7;}
 // The instance identity follows the user's data/network, not the replaceable
 // executable directory. Old shortcuts must never open a second wallet owner.
 QLocalServer scopeLifecycle;scopeLifecycle.setSocketOptions(QLocalServer::UserAccessOption);
 const auto scopeName="pgn-horizon-scope-"+QString::fromLatin1(QCryptographicHash::hash((pgn::app::mutableDataRoot(root)+"/"+installedGenesis).toUtf8(),QCryptographicHash::Sha256).toHex());
 QPointer<QWidget> scopeWindow;
 pgn::app::HorizonUiLease scopeLease(pgn::app::mutableDataRoot(root)+"/.horizon-ui-"+installedGenesis+".lock");
 if(!scopeLease.error().isEmpty()){std::cerr<<scopeLease.error().toStdString()<<"\n";return 8;}
 if(!scopeLease.owned()){
  QLocalSocket existing;existing.connectToServer(scopeName);
  if(!existing.waitForConnected(1500)){std::cerr<<"The existing Horizon session could not be contacted\n";return 8;}
  existing.write(startupArguments.contains("--start-minimized")?"running\n":"activate\n");existing.flush();if(existing.bytesToWrite())existing.waitForBytesWritten(1000);return 0;
 }
 #ifndef Q_OS_WIN
 QLocalServer::removeServer(scopeName); // Safe only after exclusive ownership.
 #endif
 if(!scopeLifecycle.listen(scopeName)){std::cerr<<"Application activation listener is unavailable\n";return 8;}
 QObject::connect(&scopeLifecycle,&QLocalServer::newConnection,&app,[&]{
  while(scopeLifecycle.hasPendingConnections()){
   auto* socket=scopeLifecycle.nextPendingConnection();socket->setReadBufferSize(16);QTimer::singleShot(2000,socket,&QLocalSocket::disconnectFromServer);
   const auto activate=[socket,&scopeWindow]{if(!socket->canReadLine())return;const auto line=socket->readLine(16);if(line=="activate\n"&&scopeWindow){scopeWindow->showNormal();scopeWindow->raise();scopeWindow->activateWindow();}socket->disconnectFromServer();};
   QObject::connect(socket,&QLocalSocket::readyRead,&app,activate);QObject::connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);if(socket->canReadLine())QTimer::singleShot(0,socket,activate);
  }
 });
 // First-start assistant (app/horizon_first_run.h). At the first ordinary start of each new
 // version, before the role is read and before anything is created or started: it
 // writes the role file and the settings that the normal start below then reads. Its
 // window stays up, on its last screen, until the main window is shown.
 const auto firstRunContext=[root,applicationDirectory,testnetMode,goldOnlyTestnet,installedGenesis](const QSettings& settings,bool used,bool mined){
  const auto bundleRoot=pgn::wallet::managedCoreBundleRoot(root,applicationDirectory);
  const auto coreRuntime=pgn::wallet::coreRuntimeDirectory(root,testnetMode);
  const auto firstRolePath=pgn::app::horizonRoleFile(pgn::app::mutableDataRoot(root));
  pgn::ui::FirstRunContext context;
  context.findings=pgn::app::inspectFirstRunData(pgn::wallet::legacyCoreDataDirectory(installedGenesis),testnetMode);
  context.defaultCorpusFolder=pgn::app::defaultExtraCorpusDirectory();
  context.validateCorpusFolder=[](const QString& folder){return pgn::app::validateExtraCorpusDirectory(folder);};
  context.validateCoreFolder=[testnetMode,bundleRoot](const QString& folder){return pgn::app::inspectExistingCoreFolder(folder,testnetMode,bundleRoot).error;};
  context.probeHardware=[root](QObject* owner,std::function<void(pgn::ui::FirstRunHardware)> done){
   const auto host=QDir(root).filePath("EngineRuntime/network/horizon-engine-host"
#ifdef _WIN32
                                       ".exe"
#endif
                                       );
   if(!QFileInfo(host).isFile()){done({});return;}
   pgn::engine::localRuntimeReading(owner,host,{"--hardware"},[done](QJsonObject value,QString){
    pgn::ui::FirstRunHardware hardware;
    if(const auto sample=pgn::engine::localHardwareSnapshot(value))for(const auto& gpu:sample->devices){
     bool counted=false;const auto bytes=gpu.memoryTotalBytes.toULongLong(&counted);
     hardware.graphicsCards.append(counted&&bytes?QStringLiteral("%1 · %2 GB").arg(gpu.name).arg(qRound(double(bytes)/1073741824.0)):gpu.name);
    }
    done(hardware);
   });
  };
  if(used){
   // The choices already made here, as this start would apply them without the assistant.
   context.current=pgn::app::currentFirstRunAnswers(settings,
       pgn::app::readStartupRole(goldOnlyTestnet,pgn::app::issuerFreeGenesis(installedGenesis),firstRolePath).role,
       mined||!pgn::update::interruptedMiningRequest(pgn::app::mutableDataRoot(root),installedGenesis).isEmpty());
   pgn::app::showConfiguredCore(context.findings,coreRuntime);
  }
  return context;
 };
 pgn::app::FirstRunLaunch launch;
 std::unique_ptr<pgn::ui::FirstRunWindow> firstRunWindow;
 QStringList firstRunNotices;
 {
  QSettings settings;
  const auto coreRuntime=pgn::wallet::coreRuntimeDirectory(root,testnetMode);
  launch.arguments=startupArguments;launch.roleChoiceOffered=goldOnlyTestnet;launch.developerLegacy=startup.developerLegacy;
  launch.installedByUpdater=pgn::app::installedByUpdater(updateState.isEmpty()?QString{}:updateState+"/installation",applicationDirectory);
  launch.applicationDirectory=applicationDirectory;
  launch.dataMovedOrReset=resetRun.has_value()||(migration&&migration->state!=pgn::app::HorizonMigrationOutcome::State::NothingToDo);
  launch.homeAvailable=!pgn::app::horizonHome().isEmpty();
  launch.disabledByEnvironment=qEnvironmentVariableIsSet(pgn::app::firstRunDisableVariable);
  launch.version=pgn::ui::inspectInstalledPackageComponentVersions(
      pgn::ui::walletComponentVersionsContext(root,coreRuntime,testnetMode),pgn::ui::ComponentInventory::Manifest).value("release_version").toString();
  const auto traces=pgn::app::inspectFirstRunTraces(settings,pgn::app::firstRunPlaces(pgn::app::mutableDataRoot(root),coreRuntime));
  const bool used=pgn::app::firstRunInstallationUsed(settings,traces,launch);
  // Only for a version that did not keep miningAtClose yet.
  const bool mined=!settings.contains(pgn::app::first_run_key::version)&&pgn::app::minedUntilLastClose(pgn::app::mutableDataRoot(root));
  if(pgn::app::beginFirstRun(settings,launch)==pgn::app::FirstRunDecision::Show){
   const auto firstRolePath=pgn::app::horizonRoleFile(pgn::app::mutableDataRoot(root));
   const auto bundleRoot=pgn::wallet::managedCoreBundleRoot(root,applicationDirectory);
   auto context=firstRunContext(settings,used,mined);
   const auto currentChoices=context.current;
   startupWindow.finish();
   firstRunWindow=std::make_unique<pgn::ui::FirstRunWindow>(std::move(context));
   scopeWindow=firstRunWindow.get();
   std::optional<std::pair<pgn::ui::FirstRunResult,pgn::app::FirstRunAnswers>> outcome;
   QEventLoop waiting;
   firstRunWindow->card()->onDone=[&outcome,&waiting](pgn::ui::FirstRunResult result,pgn::app::FirstRunAnswers answers){
    outcome.emplace(result,std::move(answers));waiting.quit();
   };
   // Closed by its channel (a remote rollback): Horizon quits as when asked to while the assistant is open,
   // so the choices already here are kept (WIZZ, 18 Dec 2026: "not-ready" until the window existed).
   closeOwned=[&waiting]{waiting.quit();};
   firstRunWindow->show();firstRunWindow->raise();firstRunWindow->activateWindow();
   waiting.exec();
   closeOwned=nullptr;
   pgn::app::FirstRunHooks hooks;
   hooks.forgetMining=[data=pgn::app::mutableDataRoot(root)]{
    try{pgn::update::clearMiningRequested(data);}catch(const std::exception& error){std::cerr<<"First start: "<<error.what()<<"\n";}
   };
   hooks.adoptCoreFolder=[testnetMode,bundleRoot,coreRuntime](const QString& folder)->QString{
    const auto chosen=pgn::app::inspectExistingCoreFolder(folder,testnetMode,bundleRoot);
    if(!chosen.error.isEmpty())return chosen.error;
    const auto bundle=pgn::wallet::readCoreBundle(bundleRoot,testnetMode?QStringLiteral("test"):QStringLiteral("main"));
    if(!bundle.error.isEmpty())return bundle.error;
    return pgn::wallet::publishWalletSetup(coreRuntime,pgn::wallet::selectedWalletDeployment(bundle.deployment,{QDir::cleanPath(folder),chosen.walletName,true},bundleRoot));
   };
   // A closed assistant, or Horizon asked to quit while it was open: the current choices, or the defaults
   // of a new installation, and it does not return for this version.
   const bool completed=outcome&&outcome->first==pgn::ui::FirstRunResult::Completed;
   firstRunNotices=(completed?pgn::app::applyFirstRun(outcome->second,settings,firstRolePath,QStringLiteral("completed"),hooks,currentChoices?&*currentChoices:nullptr)
                             :pgn::app::closeFirstRun(settings,firstRolePath,currentChoices?&*currentChoices:nullptr)).warnings;
   if(!outcome)return exitGuard.status(0);
   for(const auto& notice:firstRunNotices){std::cerr<<"First start: "<<notice.toStdString()<<"\n";firstRunWindow->card()->addLaunchNotice(notice);}
   startupWindow.mirror=[card=QPointer<pgn::ui::FirstRunCard>(firstRunWindow->card())](const QString& step){if(card)card->setLaunchStep(step);};
   startupWindow.finished=[&firstRunWindow]{firstRunWindow.reset();};
   app.processEvents(QEventLoop::ExcludeUserInputEvents);
  }
 }
 // Read by the assistant only. The health check of an update changes nothing.
 if(!startupArguments.contains("--update-healthcheck"))QSettings().remove(pgn::app::first_run_key::miningAtClose);
 // Testers' flight recorder. It must outlive the window it observes.
 pgn::app::HorizonDiagnostics flightRecorder(pgn::app::mutableDataRoot(root),testnetMode);
 if(firstRunWindow)pgn::diagnostics::recordEvent("first_run",{{"outcome",QSettings().value(pgn::app::first_run_key::outcome).toString()},
   {"notices",QJsonArray::fromStringList(firstRunNotices)}});
 const auto rolePath=pgn::app::horizonRoleFile(pgn::app::mutableDataRoot(root));
 const bool issuerFreeChain=goldOnlyTestnet&&pgn::app::issuerFreeGenesis(installedGenesis);
 const auto startupRole=pgn::app::readStartupRole(goldOnlyTestnet,issuerFreeChain,rolePath);
 const bool useLocalCore=pgn::app::horizonRoleUsesLocalCore(startupRole.role);
 const auto roleTransition=std::make_shared<pgn::app::HorizonRoleTransition>(startupRole.role,rolePath);
 QLabel* roleNotice=nullptr;
 const auto releaseVersion=goldOnlyTestnet?pgn::ui::inspectInstalledPackageComponentVersions(
     pgn::ui::walletComponentVersionsContext(root,pgn::wallet::coreRuntimeDirectory(root,testnetMode),testnetMode),
     pgn::ui::ComponentInventory::Manifest).value("release_version").toString():QString{};
 startupWindow.version=releaseVersion;
 markStartup(3,"Building the interface");
 const bool legacyResidentViewer=startup.developerLegacy&&(startupArguments.contains("--resident-viewer")||startupArguments.contains("--observe-only"));
 QString config=startup.developerLegacy&&argc>2&&!QString::fromLocal8Bit(argv[2]).startsWith("--")?QString::fromLocal8Bit(argv[2]):QString{};
 if(startup.developerLegacy&&config.isEmpty()&&QFile::exists(root+"/evidence/native-transport-recovered-20261012.json"))
  config=root+"/evidence/native-transport-recovered-20261012.json";
 HorizonMainWindow window;window.setProperty("pgn_startup_profile_state",startup.profileState);window.setProperty("pgn_startup_testnet",testnetMode);window.setProperty("pgn_startup_developer_legacy",startup.developerLegacy);window.setProperty("pgn_startup_root",root);window.setWindowTitle(testnetMode?"PGN Horizon · TESTNET":"PGN Horizon · Prime Gap Network");window.setWindowIcon(QIcon(":/frontier/app-icon.png"));
 window.setProperty("pgn_startup_role",pgn::app::horizonRoleLabel(startupRole.role));
 if(goldOnlyTestnet){
  const auto title=QStringLiteral("PGN Horizon · GOLD TESTNET");
  window.setWindowTitle(releaseVersion.isEmpty()?title:title+QStringLiteral(" · %1").arg(releaseVersion));
 }
 closeOwned=[&window,&app]{if(window.close())QTimer::singleShot(0,&app,&QCoreApplication::quit);};
 scopeWindow=&window;
 // Windows ends the session. An ordinary close stops the miners, then the node: Windows may not wait that long, so here
 // the node is asked at once, beside the rest of the close, and again if it was still starting or too busy.
 const auto nodeStopped=std::make_shared<bool>(false);
 const auto stopNode=std::make_shared<std::function<void()>>();
 *stopNode=[&window,&inspectWallet,useLocalCore,nodeStopped,again=std::weak_ptr(stopNode)]{
  if(!useLocalCore||!inspectWallet){*nodeStopped=true;return;}
  pgn::ui::stopWalletCoreForClose(inspectWallet,[&window,nodeStopped,again](QString error){
   if(error.isEmpty()){*nodeStopped=true;return;}
   QTimer::singleShot(500,&window,[again]{if(const auto stop=again.lock())(*stop)();});
  });
 };
 pgn::app::WindowsSessionEnd sessionEnd([&window]{return quintptr(window.winId());},{[&window,&closeOwned,stopNode]{
  window.setProperty("pgn_session_ending",true);
  (*stopNode)();
  if(closeOwned)closeOwned();
 },[nodeStopped]{return *nodeStopped;}});
 app.installNativeEventFilter(&sessionEnd);
 window.setProperty("pgn_update_application_root",pgn::app::cleanApplicationRoot(root));
 window.setProperty("pgn_update_data_root",pgn::app::mutableDataRoot(root));
 window.setProperty("pgn_update_core_runtime_directory",pgn::wallet::coreRuntimeDirectory(root,testnetMode));
 window.setProperty("pgn_update_genesis",installedGenesis);
 window.setProperty("pgn_update_explicit_root",explicitLegacyRoot);
 window.setProperty("pgn_horizon_home",pgn::app::horizonHome());
 if(migration){
  window.setProperty("pgn_migration_state",pgn::app::migrationStateName(migration->state));
  window.setProperty("pgn_migration_message",migration->message);
 }
 if(resetRun){
  static const char* const resetStates[]{"none","done","deferred","failed"};
  window.setProperty("pgn_reset_state",QString::fromLatin1(resetStates[static_cast<int>(resetRun->state)]));
  window.setProperty("pgn_reset_message",resetRun->message);
 }
 window.setProperty("pgn_child_job",
#ifdef Q_OS_WIN
  pgn::app::horizonChildJob()!=nullptr
#elif defined(Q_OS_LINUX)
  pgn::app::horizonWatchdogPid()!=0
#else
  false
#endif
 );
 struct CoreCloseDrain {qulonglong epoch{};bool pending{},ready{};};
 const auto coreClose=std::make_shared<CoreCloseDrain>();
 new pgn::ui::MiningWorkerCloseGuard(&window,[&window,&inspectWallet,&roleNotice,&restart,closeOwned,coreClose,roleTransition,useLocalCore,goldOnlyTestnet]{
  const auto epoch=window.property("pgn_worker_close_epoch").toULongLong();
  const bool roleClose=roleTransition->pending(epoch);
  const auto finish=[&]{
   if(!roleClose)return true;
   if(!roleTransition->commit(epoch)){
    const auto error=QStringLiteral("Horizon could not save the selected startup mode.");
    if(roleNotice){roleNotice->setText(error);roleNotice->show();}
    pgn::ui::abortMiningUpdateShutdown(&window,error);
    return false;
   }
   auto args=QCoreApplication::arguments().mid(1);
   args.removeAll(QStringLiteral("--start-hidden"));
   args.removeAll(QStringLiteral("--start-minimized"));
   args.removeAll(QStringLiteral("--update-healthcheck"));
   args.removeAll(QStringLiteral("--resume-mining"));
   args.append(QStringLiteral("--resume-mining"));
   restart=HorizonRestart{QCoreApplication::applicationFilePath(),std::move(args),QDir::currentPath()};
   return true;
  };
  if(!useLocalCore)return finish();
  if(!goldOnlyTestnet&&!window.property("pgn_update_shutdown").toBool())return true;
  if(coreClose->epoch!=epoch)*coreClose={epoch};
  if(coreClose->ready)return finish();
  if(coreClose->pending)return false;
  coreClose->pending=true;
  const QPointer<QWidget> alive(&window);
  const QPointer<QLabel> notice(roleNotice);
  auto done=[alive,notice,closeOwned,coreClose,epoch,goldOnlyTestnet](QString error){
   if(!alive||epoch!=alive->property("pgn_worker_close_epoch").toULongLong())return;
   coreClose->pending=false;
   if(!error.isEmpty()){
    if(goldOnlyTestnet&&notice){notice->setText(error);notice->show();}
    pgn::ui::abortMiningUpdateShutdown(alive.data(),error);
    return;
   }
   coreClose->ready=true;
   QTimer::singleShot(0,alive.data(),[alive,closeOwned,epoch]{
    if(alive&&epoch==alive->property("pgn_worker_close_epoch").toULongLong())closeOwned();
   });
  };
  if(goldOnlyTestnet)pgn::ui::stopWalletCoreForClose(inspectWallet,std::move(done),[notice](QString text){
   if(notice){notice->setText(text);notice->show();}
  },window.property("pgn_update_shutdown").toBool());
  else pgn::ui::stopWalletCoreForUpdate(inspectWallet,std::move(done));
  return false;
 });
 updateOwned=[&window,&inspectWallet,&captureMiningUpdate,pendingUpdateResume,closeOwned,roleTransition]{
  if(!inspectWallet)return QJsonObject{{"accepted",false},{"error","Wallet lifecycle is not ready"}};
  if(roleTransition->pending(window.property("pgn_worker_close_epoch").toULongLong()))
   return QJsonObject{{"accepted",false},{"error","Horizon is already restarting to change modes"}};
  if(!window.property("pgn_update_shutdown").toBool()){
   try{const auto choices=captureMiningUpdate?captureMiningUpdate():QJsonArray{};pgn::update::saveMiningUpdateResume(window.property("pgn_update_data_root").toString(),window.property("pgn_update_genesis").toString(),choices);*pendingUpdateResume=choices;window.setProperty("pgn_update_abort_resume_ready",true);}
   catch(const std::exception& error){return QJsonObject{{"accepted",false},{"error",QString::fromUtf8(error.what())}};}
   window.setProperty("pgn_update_shutdown_error",QString{});window.setProperty("pgn_update_shutdown",true);
   QTimer::singleShot(50,&window,closeOwned);
  }
  return QJsonObject{{"accepted",true},{"scope","ORDERED_MINING_DRAIN_THEN_OWNED_CORE_STOP"}};
 };

 if(const auto* screen=window.screen()){const auto size=screen->availableGeometry().size();window.resize(qMin(1380,qMax(800,size.width()-32)),qMin(970,qMax(600,size.height()-48)));}
 else window.resize(1380,970);
 window.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
 auto* shell=new QWidget;auto* box=new QVBoxLayout(shell);box->setContentsMargins(0,0,0,0);box->setSpacing(0);
  auto* top=new QFrame;top->setObjectName("horizonCoinNavigation");top->setStyleSheet(HorizonPrimaryNavigationStyle());auto* topBox=new QHBoxLayout(top);topBox->setContentsMargins(14,5,14,5);topBox->setSpacing(8);top->setFixedHeight(43);
 auto* homeButton=new QPushButton(HorizonHomeIcon(),"HOME\nTODAY AT A GLANCE",top);homeButton->setIconSize({17,17});
 homeButton->setObjectName("pgn-primary-home-tab");homeButton->setCheckable(true);
 homeButton->setFixedSize(HorizonPrimaryTabWidth,33);homeButton->setCursor(Qt::PointingHandCursor);topBox->addWidget(homeButton);
 auto* homeFeed=new pgn::app::HomeFeed(&window);
 homeFeed->chain(goldOnlyTestnet?QStringLiteral("Gold testnet"):testnetMode?QStringLiteral("Testnet"):QStringLiteral("PGN"));
 auto* pgn=new MiningStatusButton("PGN\nPRIME GAP SEARCH",top);pgn->setMinimumWidth(HorizonPrimaryTabWidth);pgn->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);pgn->setCursor(Qt::PointingHandCursor);pgn->setCheckable(true);pgn->setChecked(true);
  pgn->setObjectName("pgn-primary-mining-tab");pgn->setFixedHeight(33);topBox->addWidget(pgn);
 auto* walletButton=new QPushButton("WALLET\nPGN CORE CLIENT",top);walletButton->setObjectName("pgn-primary-wallet-tab");walletButton->setCheckable(true);walletButton->setFixedWidth(HorizonPrimaryTabWidth);walletButton->setCursor(Qt::PointingHandCursor);
  auto* networkSummary=new pgn::ui::NetworkStatusLabel("NETWORK · CONNECTING");networkSummary->setObjectName("pgn-global-network-status");networkSummary->setStyleSheet("font:9px monospace;color:#f6c566;padding:3px 12px;");
  auto networkObservation=std::make_shared<std::optional<pgn::wallet::ChainObservation>>();
  const auto lightState=QDir(pgn::app::mutableDataRoot(root)).filePath("light-worker");
  const auto ownedGatewayDirectory=QDir(pgn::app::mutableDataRoot(root)).filePath("runtime/gold-gateway");
  // Tasks 81 and 82: on an issuer-free chain a Light Miner finds its full node on the network by itself.
  const bool peerLightMiner=issuerFreeChain&&!useLocalCore;
  const auto lightGatewayDirectory=QDir(pgn::app::mutableDataRoot(root)).filePath("runtime/light-gateway");
  // A gateway of this computer goes on serving while a miner here finishes its ticket and the window closes.
  const auto gatewayStillUsed=std::make_shared<std::function<bool()>>();
  const auto keepGateway=[gatewayStillUsed]{return *gatewayStillUsed&&(*gatewayStillUsed)();};
  if(peerLightMiner)(new pgn::app::HorizonLightGateway(&window,root,lightGatewayDirectory,installedGenesis,
      pgn::wallet::managedCoreBundleRoot(root,applicationDirectory),pgn::wallet::defaultCoreDataDirectory(installedGenesis),lightState))->keepWhile(keepGateway);
  const auto pairedExecutor=goldOnlyTestnet?pgn::app::horizonC3Executor(lightState,installedGenesis):std::nullopt;
  const auto lightEnvironment=goldOnlyTestnet
      ?pgn::app::lightLaunchEnvironment(root,installedGenesis,lightState,false,applicationDirectory)
      :QProcessEnvironment{};
  pgn::app::HorizonLightStatus* gatewayStatus=nullptr;
  if(goldOnlyTestnet){
   // Plan 81: an issuer-free full node reads its own gateway, never one on another machine.
   const bool ownGateway=issuerFreeChain&&useLocalCore;
   const auto statusOf=[lightEnvironment,ownGateway,ownedGatewayDirectory,peerLightMiner,lightGatewayDirectory,installedGenesis](){
    auto environment=lightEnvironment;
    if(peerLightMiner)return pgn::app::preferLightGateway(environment,lightGatewayDirectory,installedGenesis)?environment:QProcessEnvironment{};
    if(ownGateway&&!pgn::app::preferOwnedGoldWork(environment,ownedGatewayDirectory,installedGenesis))return QProcessEnvironment{};
    return environment;
   };
   const auto authoritiesOf=[](const QProcessEnvironment& environment){
    const auto ca=environment.value("PGN_HORIZON_LIGHT_CA");
    return ca.isEmpty()?QList<QSslCertificate>{}:QSslCertificate::fromPath(ca);
   };
   const auto statusEnvironment=statusOf();
   gatewayStatus=new pgn::app::HorizonLightStatus(&window,installedGenesis,
       QUrl(statusEnvironment.value("PGN_HORIZON_LIGHT_ORIGIN"),QUrl::StrictMode),
       statusEnvironment.value("PGN_HORIZON_LIGHT_PIN").toLatin1(),authoritiesOf(statusEnvironment),!useLocalCore,
       peerLightMiner?QJsonArray{}:pgn::app::lightStatusFallbacks(statusEnvironment,installedGenesis,applicationDirectory));
   gatewayStatus->setObjectName("pgn-gateway-status");
   if((ownGateway||peerLightMiner)&&!gatewayStatus->configured()){
    // A new node provisions its gateway after Horizon starts, and a Light Miner finds its full node then:
    // the status learns it in this session.
    auto* provisioned=new QTimer(gatewayStatus);
    provisioned->setInterval(peerLightMiner?500:3000);
    QObject::connect(provisioned,&QTimer::timeout,gatewayStatus,[provisioned,status=gatewayStatus,statusOf,authoritiesOf]{
     const auto environment=statusOf();
     if(environment.contains("PGN_HORIZON_LIGHT_ORIGIN")
        &&status->configure(QUrl(environment.value("PGN_HORIZON_LIGHT_ORIGIN"),QUrl::StrictMode),
                            environment.value("PGN_HORIZON_LIGHT_PIN").toLatin1(),authoritiesOf(environment)))
      provisioned->stop();
    });
    provisioned->start();
   }
  }
  auto* lightStatus=useLocalCore?nullptr:gatewayStatus;
  const auto displayGoldTestnetHead=[networkSummary](const QString& height,const QString& state,const char* color,bool syncing,qint64 tipTime=0){
   const auto style=QString("QLabel{color:%1;font:12px Consolas;padding:3px 8px;}").arg(QString::fromLatin1(color));
   if(networkSummary->styleSheet()!=style)networkSummary->setStyleSheet(style);
   networkSummary->setBusy(syncing);
   networkSummary->setHead(height,state,tipTime);
  };
  const auto displayWalletConnection=[walletButton](bool online,const QString& tooltip){
   const auto icon=[](const QColor& color){
    QPixmap pixels(14,14);pixels.fill(Qt::transparent);
    QPainter painter(&pixels);painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);painter.setBrush(color);painter.drawEllipse(QRectF(3,3,8,8));
    return QIcon(pixels);
   };
   static const auto green=icon(QColor("#39dc8a")),red=icon(QColor("#ff5d6c"));
   const auto& light=online?green:red;
   if(walletButton->icon().cacheKey()!=light.cacheKey())walletButton->setIcon(light);
   walletButton->setIconSize(QSize(14,14));
   walletButton->setToolTip(tooltip);
   walletButton->setProperty("pgn_core_online",online);
  };
  const auto catchUp=std::make_shared<pgn::ui::ChainCatchUp>();
   const auto displayNetwork=[networkSummary,displayGoldTestnetHead,displayWalletConnection,networkObservation,catchUp,testnetMode,goldOnlyTestnet,lightStatus,&inspectWallet,homeFeed]{
   pgn::ui::NodePresence::reading=-1;
   if(lightStatus){
    const auto height=lightStatus->height();
    const auto issue=lightStatus->issue();
    const bool syncing=issue.isEmpty()&&!lightStatus->ready();
    const auto state=!issue.isEmpty()?QString("CONNECTION UNAVAILABLE"):
      height<0?QString("CONNECTING"):syncing?QString("SYNCING"):QString("UP TO DATE");
    displayGoldTestnetHead(height<0?QString{}:QString::number(height),state,
      !issue.isEmpty()?"#ffbd69":syncing?"#8dccff":"#69efc5",syncing);
    networkSummary->setToolTip(issue);
    const bool online=lightStatus->ready();
     homeFeed->head(lightStatus->verifiedTip(),height,{}, {},state);
    displayWalletConnection(online,online?QStringLiteral("Verified wallet gateway connected"):
        QStringLiteral("Waiting for a fresh, verified wallet gateway response"));
    return;
   }
   const auto& anchor=*networkObservation;
   const auto link=inspectWallet?pgn::wallet::coreLinkState(inspectWallet->property("pgn_core_link_state").toString()):pgn::wallet::CoreLinkState::Starting;
   const auto now=QDateTime::currentDateTimeUtc();
   using Condition=pgn::wallet::NetworkLinkCondition;
   const auto condition=pgn::wallet::networkLinkCondition(link,anchor,now);
   const bool online=pgn::wallet::verifiedCoreOnline(link,anchor,now);
   displayWalletConnection(online,online?QStringLiteral("Verified Core connected"):
       QStringLiteral("Waiting for a fresh, verified Core response"));
   if(!online){
    homeFeed->head({},-1,{}, {},QStringLiteral("Waiting for verified Core"));
    const auto caption=condition==Condition::WarmingUp?QString("CORE · LOADING CHAIN DATA"):
     condition==Condition::Connecting?QString("NETWORK · CONNECTING"):
     condition==Condition::Disconnected?QString("WALLET NODE · DISCONNECTED"):
     condition==Condition::Unverified?QString("CORE · IDENTITY NOT VERIFIED"):
     condition==Condition::Unavailable?QString("CORE READ UNAVAILABLE · RETRYING"):QString("NETWORK STATUS · REFRESHING");
    const bool stopped=condition==Condition::Disconnected||condition==Condition::Unverified;
    if(goldOnlyTestnet)displayGoldTestnetHead(anchor?QString::number(anchor->height):QString{},
      stopped?QString("CONNECTION UNAVAILABLE"):QString("CONNECTING"),stopped?"#ffbd69":"#8dccff",!stopped,anchor?anchor->tipTime.value_or(0):0);
    else{
     const auto waitingStyle=QString("QLabel{color:%1;font:12px Consolas;padding:3px 8px;}").arg(stopped?"#ff6474":"#8dccff");
     if(networkSummary->styleSheet()!=waitingStyle)networkSummary->setStyleSheet(waitingStyle);
     networkSummary->setBusy(!stopped);networkSummary->setText(caption);
    }
    networkSummary->setToolTip(inspectWallet?inspectWallet->property("pgn_core_link_detail").toString():QString("Waiting for the verified Core"));
    return;
   }
   const auto peers=anchor->peers?QString::number(*anchor->peers):QStringLiteral("—");
   const bool reading=catchUp->observe(anchor->height,anchor->tipTime.value_or(0),now.toMSecsSinceEpoch(),now.toSecsSinceEpoch());
   const bool idleChain=!reading&&condition==Condition::Current&&anchor->nativePeerCaughtUp&&anchor->oldTipAt(now);
   const bool syncing=condition==Condition::Syncing||(reading&&condition==Condition::Current);
   pgn::ui::NodePresence::reading=syncing?anchor->height:-1;
   const auto state=condition==Condition::NoPeers?QStringLiteral("NO PEERS"):
     condition==Condition::PeersUnknown?QStringLiteral("PEER STATUS UNAVAILABLE"):
     condition==Condition::SyncUnknown?QStringLiteral("SYNC UNKNOWN"):
     syncing?QStringLiteral("SYNCING"):
     idleChain?QStringLiteral("NO RECENT BLOCK"):QStringLiteral("UP TO DATE");
   const bool attention=condition==Condition::NoPeers||condition==Condition::PeersUnknown||
     condition==Condition::SyncUnknown||idleChain;
   const auto networkStyle=QString("QLabel{color:%1;font:12px Consolas;padding:3px 8px;}").arg(attention?"#ffbd69":syncing?"#8dccff":"#69efc5");
   if(networkSummary->styleSheet()!=networkStyle)networkSummary->setStyleSheet(networkStyle);
   const auto peersLabel=peers+QString(anchor->peers&&*anchor->peers<=1?" PEER":" PEERS");
   homeFeed->head(anchor->tipHash,anchor->height,
       anchor->tipTime?QDateTime::fromSecsSinceEpoch(*anchor->tipTime,Qt::UTC):QDateTime{},
       anchor->peers&&*anchor->peers>=0?std::optional<quint64>(quint64(*anchor->peers)):std::nullopt,state);
   networkSummary->setBusy(syncing);
   const bool headersAhead=anchor->headerHeight&&*anchor->headerHeight>anchor->height;
   const auto coordinationHeight=headersAhead
      ?QString("%1 / %2").arg(anchor->height).arg(*anchor->headerHeight)
      :QString::number(anchor->height);
   const auto storage=inspectWallet?inspectWallet->property("pgn_native_block_storage").toJsonObject():QJsonObject{};
   const auto coordinationSize=pgn::ui::nativeBlockStorageSuffix(storage,*anchor,"coordination_bytes");
   const auto gold=testnetMode?pgn::ui::walletGoldBlockReading(inspectWallet,*anchor,now):std::nullopt;
   if(goldOnlyTestnet){
    displayGoldTestnetHead(coordinationHeight,state,attention?"#ffbd69":syncing?"#8dccff":"#69efc5",syncing,anchor->tipTime.value_or(0));
   }else if(testnetMode){
    const auto goldCount=gold?QString::number(gold->count):QStringLiteral("—");
    networkSummary->setText(QString("TESTNET · GOLD BLOCKS %1 · COORDINATION BLOCKS %2 · %3 · %4")
       .arg(goldCount+(gold&&gold->atTip?pgn::ui::nativeBlockStorageSuffix(storage,*anchor,"gold_bytes"):QString{}),
            coordinationHeight+coordinationSize,peersLabel,state));
   }else{
    networkSummary->setText(QString("NETWORK · COORDINATION BLOCKS %1 · %2 · %3")
       .arg(coordinationHeight+coordinationSize,peersLabel,state));
   }
   const auto verifiedTip=QString(goldOnlyTestnet?"Verified Core observation: %1\nChain: %2\nTip: %3\nChain height: %4":
      "Verified Core observation: %1\nChain: %2\nTip: %3\nTechnical coordination ledger height: %4")
      .arg(anchor->observedUtc.toUTC().toString(Qt::ISODateWithMs),anchor->genesis,anchor->tipHash).arg(anchor->height);
   const auto idleHint=QStringLiteral("Core is caught up with the configured peer. The verified local chain tip is more than 24 hours old.\n\n");
   const auto goldHint=gold&&!gold->atTip?
      QString(goldOnlyTestnet?"\nGold blocks last verified at height %1. Refreshing for the current tip.":
        "\nGold blocks last verified at coordination block %1. Refreshing for the current tip.").arg(gold->height):QString{};
   const auto chainSize=inspectWallet?inspectWallet->property("pgn_chain_size_bytes"):QVariant{};
   networkSummary->setToolTip((idleChain?idleHint:QString{})+verifiedTip+pgn::ui::chainDiskUsageLine(chainSize)+goldHint);
  };
  auto* networkClock=new QTimer(&window);networkClock->setObjectName("pgn-network-clock");networkClock->setInterval(1000);QObject::connect(networkClock,&QTimer::timeout,&window,displayNetwork);networkClock->start();
 walletButton->setToolTip("Native PGN wallet integrated here, with verified chain identity and protected local keys.");
  walletButton->setFixedHeight(33);topBox->addWidget(walletButton);
 auto* socialButton=new QPushButton("SOCIAL\nCOMMUNITY SPACE",top);socialButton->setObjectName("pgn-primary-social-tab");socialButton->setCheckable(true);socialButton->setFixedSize(HorizonPrimaryTabWidth,33);socialButton->setCursor(Qt::PointingHandCursor);socialButton->setShortcut(QKeySequence("Alt+S"));socialButton->setToolTip("Chat and miner ranking. Alt+S opens Social.");topBox->addWidget(socialButton);
 // Alex, 10 Dec 2026: the longest label had the narrowest button ("COMMUNITY SPAC"). The three primary tabs share one
 // width, measured on their own labels in their own font (the checked tab's 5 px edge and the notification dot included),
 // never below HorizonPrimaryTabWidth.
 auto* socialNotification=pgn::ui::attachNotificationDot(socialButton);
 // The PGN tab grows when its mining cards appear (one small card each): all three follow, and the dot moves with SOCIAL's corner.
 const auto sharePrimaryWidth=[pgn,homeButton,walletButton,socialButton,socialNotification]{
  int need=std::max(HorizonPrimaryTabWidth,pgn->neededWidth());
  for(QAbstractButton* b:{static_cast<QAbstractButton*>(pgn),static_cast<QAbstractButton*>(homeButton),static_cast<QAbstractButton*>(walletButton),static_cast<QAbstractButton*>(socialButton)}){
   b->ensurePolished();const QFontMetrics metrics(b->font());
   for(const auto& line:b->text().split('\n'))need=std::max(need,metrics.horizontalAdvance(line)+2*14+5+2+14);}
  pgn->setMinimumWidth(0);pgn->setFixedWidth(need);homeButton->setFixedWidth(need);walletButton->setFixedWidth(need);socialButton->setFixedWidth(need);
  socialNotification->move(need-socialNotification->width()-3,3);};
 sharePrimaryWidth();pgn->widthNeeded=sharePrimaryWidth;
 for(auto* tab:{homeButton,walletButton,socialButton})new pgn::ui::PrimaryTabLight(tab);
 topBox->addStretch(1);
  auto* tabs=new QTabWidget;auto* canvas=pgn::ui::createMiningCanvas();
  auto* miningPage=new QWidget;miningPage->setObjectName("pgn-mining-page");auto* miningLayout=new QVBoxLayout(miningPage);miningLayout->setContentsMargins(0,0,0,0);miningLayout->setSpacing(0);
  pgn::ui::configureMiningDashboard(canvas);miningLayout->addWidget(canvas);auto* ticketProgressRail=new pgn::ui::MiningTicketProgress;miningLayout->addWidget(ticketProgressRail);ticketProgressRail->bindSourceCanvas(canvas);
  // GA (9 Dec 2026): this person's miners on the network today, from the Social leaderboard; empty until it arrives.
  auto* ownMinersBand=new QLabel(miningPage);ownMinersBand->setObjectName("pgn-mining-own-miners");ownMinersBand->setWordWrap(true);ownMinersBand->setStyleSheet("font:12px 'Segoe UI';color:#9fb3c8;padding:6px 18px;");ownMinersBand->hide();miningLayout->addWidget(ownMinersBand);
  auto* testnetSummary=new QLabel("TESTNET · connecting to the mining engine",miningPage);testnetSummary->setObjectName("pgn-testnet-mining-summary");testnetSummary->setStyleSheet("font:12px monospace;color:#69efc5;padding:14px 18px;");testnetSummary->setWordWrap(true);auto* miningToggle=new QPushButton("Start mining",miningPage);miningToggle->setObjectName("pgn-testnet-mining-toggle");miningToggle->setCheckable(true);miningToggle->setMinimumHeight(36);miningToggle->hide();auto* testnetProgress=new QProgressBar(miningPage);testnetProgress->setObjectName("pgn-testnet-ticket-progress");testnetProgress->setRange(0,1000);testnetProgress->setFormat("Range progress · %p%");testnetSummary->hide();testnetProgress->hide();
  const auto legacyArchiveGenesis=explicitLegacyRoot&&goldOnlyTestnet?installedGenesis:QString{};
  auto* miningResults=pgn::ui::createMiningResultsView(root,nullptr,testnetMode,goldOnlyTestnet,legacyArchiveGenesis);ticketProgressRail->bindResultsView(miningResults);auto* resultScroll=new QScrollArea;resultScroll->setObjectName("pgn-mining-results-scroll");resultScroll->setWidgetResizable(true);resultScroll->setFrameShape(QFrame::NoFrame);resultScroll->setWidget(miningResults);
  if(lightStatus){
   lightStatus->onHead=[miningResults,installedGenesis,homeFeed,lightStatus](qint64 height,const QString& tip){
    pgn::ui::observeMiningNetworkTip(miningResults,installedGenesis,tip,height);
    if(lightStatus->ready())homeFeed->head(tip,height,{}, {},QStringLiteral("UP TO DATE"));
   };
    lightStatus->onMetrics=[miningResults,installedGenesis,homeFeed](const QJsonObject& metrics){
    pgn::ui::presentMiningNetworkMetrics(miningResults,metrics,installedGenesis);
    homeFeed->metrics(metrics);
   };
  }
  // In a short window the content keeps its readable minimum and scrolls;
  // the viewport itself may shrink so expanded Records never crosses footer.
  resultScroll->setMinimumHeight(0);resultScroll->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);miningLayout->addWidget(resultScroll,1);
  auto* records=pgn::ui::createRecordSubmissionView(root,nullptr,testnetMode);inspectRecords=records;pgn::ui::bindRecordEligibility(records,[miningResults,ticketProgressRail,homeFeed](const QJsonArray& pairs){pgn::ui::presentMiningRecordEligibility(miningResults,pairs);ticketProgressRail->setRecordEligibility(pairs);homeFeed->candidates(pairs);});miningLayout->addWidget(records);tabs->addTab(miningPage,"Mining");
 auto* productivityTimer=new QTimer(&window);productivityTimer->setObjectName("pgn-productivity-clock");productivityTimer->setInterval(1000);QObject::connect(productivityTimer,&QTimer::timeout,&window,[canvas,miningResults,&inspectWallet]{const auto width=inspectWallet?inspectWallet->property("pgn_network_ticket_width").toString():QString{};pgn::ui::presentMiningProductivity(miningResults,pgn::ui::miningDeviceRates(canvas),width);});productivityTimer->start();
 auto* bookings=new pgn::booking::BookingModel(root,&window);
 pgn::ui::bindBookingModel(canvas,bookings);
 inspectCanvas=canvas;
 if(!testnetMode)pgn::ui::bindObservationCatalog(canvas,pgn::app::mutableDataRoot(root)+"/runtime/prototype-observations.sqlite");
 if(!testnetMode)pgn::ui::bindNativeCatalog(canvas,pgn::app::mutableDataRoot(root)+"/runtime/scientific-history.sqlite");
 // New source gaps have no UTC dates. LENGTH opens the whole retained archive;
 // TIME remains available explicitly without inventing dates for those gaps.
 pgn::ui::selectNativeGraphAxis(canvas,"length");
 QWidget* community=nullptr;QTableWidget* testnetTickets=nullptr;
 pgn::ui::NetworkWorkView* networkWork=nullptr;pgn::ui::AuditAnimationView* auditAnimation=nullptr;
 // The one power of the network, for tab 01, the graph and the Explorer (Alex, 24 Dec 2026).
 pgn::ui::NetworkPowerFeed* networkPower=nullptr;
 if(testnetMode){
  const auto seenWorkPage=std::make_shared<bool>(false);
  // Until this node's service answers, the Core's page is completed by the last one the service gave (Alex, 22 Dec 2026).
  const auto lastWorkPage=std::make_shared<pgn::ui::RememberedWorkPage>(pgn::app::mutableDataRoot(root)+"/runtime/last-ticket-page.json",true);
  if(goldOnlyTestnet&&gatewayStatus){
   networkPower=new pgn::ui::NetworkPowerFeed(installedGenesis,pgn::app::mutableDataRoot(root)+"/runtime/network-power.json",&window);
   networkPower->readPage=[gatewayStatus](int offset,pgn::ui::NetworkPowerFeed::Reply done){
    if(!gatewayStatus->ready())return false;
    gatewayStatus->readWorkView("tickets",offset,pgn::ui::NetworkPowerFeed::PageRows,{},std::move(done));return true;};
   networkPower->changed=[networkPower,view=QPointer<QWidget>(miningResults)]{
    if(view)pgn::ui::presentMiningNetworkPower(view,networkPower->now());};
   networkPower->start();
  }
  // A page of the Core of this computer, completed by the last one its service gave. Nobody else is asked.
  const auto localPage=[&inspectWallet,lastWorkPage,goldOnlyTestnet](int offset,std::function<void(QJsonObject,QString)> done){
   pgn::ui::readWalletTicketPage(inspectWallet,offset,[offset,lastWorkPage,goldOnlyTestnet,done=std::move(done)](QJsonObject page,QString error){
    // The kept page is read from the disk beside the interface, once; the Core's page waits for it and is then shown.
    if(goldOnlyTestnet&&offset==0&&error.isEmpty()){lastWorkPage->whenRead([lastWorkPage,page,done]{done(lastWorkPage->complete(page,QDateTime::currentSecsSinceEpoch()),{});});return;}
    done(std::move(page),std::move(error));
   });
  };
  const auto workReader=[localPage,&inspectWallet,&window,useLocalCore,goldOnlyTestnet,workGateway=goldOnlyTestnet?gatewayStatus:lightStatus,
                         seenWorkPage,lastWorkPage,networkPower]
      (int offset,const QString& id,std::function<void(QJsonObject,QString)> consume,bool newestOnly=false){
   // Said to the diagnostics: which source served the page, and why the gateway did not when it did not.
   const auto note=[shell=QPointer<QWidget>(&window)](const char* source,const QString& reason){
    if(!shell)return;
    shell->setProperty("pgn_work_page_source",QString::fromLatin1(source));
    shell->setProperty("pgn_work_page_reason",reason);
   };
   const auto local=[localPage,&inspectWallet,offset,id,lastWorkPage](std::function<void(QJsonObject,QString)> done){
    if(id.isEmpty())localPage(offset,std::move(done));
    else pgn::ui::readWalletTicketDetails(inspectWallet,id,[id,lastWorkPage,done=std::move(done)](QJsonObject ticket,QString error){
     if(!error.isEmpty())if(auto kept=lastWorkPage->ticket(id);!kept.isEmpty()){done(std::move(kept),{});return;}
     done(std::move(ticket),std::move(error));
    });
   };
   // The Core can open the table with historical rows. Once the live view is
   // loaded, keep its pending rows and dates during a temporary relay outage.
   const auto mayReadLocal=[useLocalCore,goldOnlyTestnet,seenWorkPage]{
    return useLocalCore&&(!goldOnlyTestnet||!*seenWorkPage);
   };
   if(workGateway&&workGateway->ready()){
    workGateway->readWorkView("tickets",offset,id.isEmpty()?100:1,id,
      [mayReadLocal,local,note,workGateway,seenWorkPage,lastWorkPage,networkPower,offset,page=id.isEmpty(),consume=std::move(consume)](QJsonObject view,QString error)mutable{
       if(error.isEmpty()&&page)*seenWorkPage=true;
       if(error.isEmpty()&&page&&offset==0)lastWorkPage->keep(view,QDateTime::currentSecsSinceEpoch());
       if(error.isEmpty()&&page&&offset==0&&networkPower)networkPower->observe(view);
       const bool fallBack=!error.isEmpty()&&mayReadLocal();
       const auto detail=error.isEmpty()?QString{}:workGateway->workFailure();
       note(fallBack?"core":"gateway",detail.isEmpty()?error:error+QStringLiteral(" (")+detail+QLatin1Char(')'));
       if(fallBack)local(std::move(consume));
       else consume(std::move(view),std::move(error));
      },newestOnly);
   }else if(mayReadLocal()){
    note("core",!workGateway?QStringLiteral("no gateway status"):!workGateway->configured()?QStringLiteral("gateway not configured")
         :workGateway->issue().isEmpty()?QStringLiteral("gateway has no verified head yet"):workGateway->issue());
    local(std::move(consume));
   }else{
    note("none",QStringLiteral("gateway not ready"));
    consume({},QStringLiteral("Verified network work is unavailable"));
   }
  };
  networkWork=new pgn::ui::NetworkWorkView([workReader](int offset,auto consume){
   workReader(offset,{},std::move(consume));
  },[workReader](const QString& id,auto consume){
   workReader(0,id,std::move(consume));
  },nullptr,[&inspectWallet,lightStatus](const QString& start,const QString& end,int bins,auto consume){
   if(lightStatus)lightStatus->readTicketAtlas(start,end,bins,std::move(consume));
   else pgn::ui::readWalletTicketAtlas(inspectWallet,start,end,bins,std::move(consume));
  });
  // The last page known shows at once; the node's own answer then replaces it (Alex, 23 Dec 2026).
  if(goldOnlyTestnet)lastWorkPage->whenRead([lastWorkPage,installedGenesis,view=QPointer<pgn::ui::NetworkWorkView>(networkWork)]{
   if(view)view->showKept(lastWorkPage->alone(installedGenesis,QDateTime::currentSecsSinceEpoch()));});
  if(goldOnlyTestnet)QObject::connect(&app,&QCoreApplication::aboutToQuit,networkWork,[lastWorkPage]{lastWorkPage->flush();});
  // The tickets and the chat tell the same thing of the node of this computer.
  if(useLocalCore&&goldOnlyTestnet)networkWork->nodeTrouble=[&inspectWallet,presence=std::make_shared<pgn::ui::NodePresence>()]{
   return inspectWallet?presence->trouble(presence->observe(inspectWallet),inspectWallet->property("pgn_core_link_detail").toString()):QString{};};
  // Positions counted by this computer prove that the computation of its ticket has begun.
  networkWork->runningHere=[canvas=QPointer<QObject>(canvas)]{
   const auto frame=canvas?canvas->property("pgn_network_ticket_frame").toJsonObject():QJsonObject{};
   const auto positions=frame.value("positions").toVariant().toString();
   return frame.value("work_role")=="search"&&!positions.isEmpty()&&positions!="0"?frame.value("request_id").toString():QString{};};
  networkWork->latestPageReader=[workReader](int offset,auto done){workReader(offset,{},std::move(done),true);};
  // The Explorer shows every ticket in progress: one reading of the whole list, never a reading of it for each page.
  networkWork->wholeListReader=[workGateway=goldOnlyTestnet?gatewayStatus:lightStatus](int most,qint64 held,std::function<bool()> heard,std::function<void(QJsonObject,QString)> done){
   if(!workGateway||!workGateway->ready())return false;workGateway->readWorkList(most,held,std::move(heard),std::move(done));return true;};
  if(useLocalCore)networkWork->localPageReader=localPage;
  if(useLocalCore&&!goldOnlyTestnet)networkWork->setTicketNumberReader([&inspectWallet](const QString& number,auto done,auto summary){pgn::ui::readWalletTicketNumber(inspectWallet,number,std::move(done),std::move(summary));});
  else if(useLocalCore||lightStatus)networkWork->setTicketNumberReader([&inspectWallet,useLocalCore,lightStatus,workReader](const QString& number,auto done,auto summary){
   pgn::wallet::readTicketNumberFromAtlas(number,{},
    [&inspectWallet,useLocalCore,lightStatus](const QString& start,const QString& end,int bins,pgn::wallet::TicketAtlasReply reply){
     if(useLocalCore)pgn::ui::readWalletTicketAtlas(inspectWallet,start,end,bins,std::move(reply));
     else lightStatus->readTicketAtlas(start,end,bins,std::move(reply));
    },[workReader](const QString& request,pgn::wallet::TicketAtlasReply reply){workReader(0,request,std::move(reply));},
    std::move(done),std::move(summary));
  });
  if(useLocalCore&&goldOnlyTestnet)networkWork->initialPageReady=[networkObservation,installedGenesis](const QJsonObject& page){
   const auto& head=*networkObservation;
   if(!head||!head->freshAt(QDateTime::currentDateTimeUtc())||head->genesis!=installedGenesis||
      head->synchronizing.value_or(head->coreInitialBlockDownload.value_or(false))||
      (head->headerHeight&&*head->headerHeight>head->height))return false;
   if(page.isEmpty())return true;
   const auto height=page.value("height").toInteger(-1);
   return page.value("genesis")==head->genesis&&
          (height>head->height||(height==head->height&&page.value("bestblockhash")==head->tipHash));
  };
  if(!useLocalCore||goldOnlyTestnet)networkWork->setRefreshInterval(20000);
  if(useLocalCore&&goldOnlyTestnet)networkWork->provisionalPage=[seenWorkPage]{return !*seenWorkPage;};
  // Issued column: on a chain without an issuer, the bounding ledger record's header time from the local Core.
  if(useLocalCore)networkWork->setBlockTimeReader([&inspectWallet](qint64 height,std::function<void(QString,qint64)> done){
   auto* runtime=pgn::ui::walletNetworkRuntime(inspectWallet);
   if(!runtime||height<=0||height>1000000000){done({},-1);return;}
   runtime->readBlockAtHeight(int(height),[done,height](QJsonObject block,QString error){
    if(!error.isEmpty()||block.value("height").toInteger(-1)!=height){done({},-1);return;}
    done(block.value("hash").toString(),block.value("time").toInteger(-1));
   });
  });
  if(goldOnlyTestnet)networkWork->onNetworkTicketCounts=[miningResults](qint64 total,qint64 confirmed){
   pgn::ui::presentMiningNetworkTicketCounts(miningResults,total,confirmed);
  };
  if(goldOnlyTestnet)networkWork->onNetworkGoldState=[miningResults](const QJsonObject& state){
   pgn::ui::presentMiningNetworkGoldState(miningResults,state);
  };
  networkWork->setTicketCacheAnchorValidator([networkObservation](const QJsonObject& snapshot){
   const auto& current=*networkObservation;
   return current&&current->freshAt(QDateTime::currentDateTimeUtc())&&
      current->genesis==snapshot.value("genesis").toString()&&
      current->tipHash==snapshot.value("bestblockhash").toString()&&
      current->height==snapshot.value("height").toInteger(-1);
  });community=networkWork;}else community=pgn::ui::createCommunityView(bookings,nullptr,[canvas](const QString& id){return pgn::ui::miningDeviceAccent(canvas,id);});tabs->addTab(community,testnetMode?"Network work":"Community");
 // The graph of tab 02 colours the blocks whose Gold beat the best merit of the chain (Alex, 22 Dec 2026).
 std::function<void(const QJsonArray&)> showRecordBlocks;
#if defined(Q_OS_WIN) || defined(PGN_LINUX_NUMBER_LENS)
 if(networkWork){auto* animation=new pgn::ui::AuditAnimationView([&inspectWallet,useLocalCore,gatewayStatus,goldOnlyTestnet](qint64 height,const QString& hash,const QJsonArray& watched,auto done){
  if(useLocalCore){
   pgn::ui::readWalletAuditActivity(inspectWallet,height,hash,watched,
    [gatewayStatus,goldOnlyTestnet,height,hash,watched,done=std::move(done)](QJsonObject confirmed,QString error)mutable{
     if(error.isEmpty()&&goldOnlyTestnet)confirmed.insert("gateway_audit_backlog",QJsonValue::Null);
     if(!error.isEmpty()||!gatewayStatus||!gatewayStatus->ready()){
      done(std::move(confirmed),std::move(error));return;
     }
     gatewayStatus->readAuditActivity(height,hash,watched,
      [confirmed=std::move(confirmed),height,watched,done=std::move(done)](QJsonObject relay,QString relayError)mutable{
       const auto native=confirmed.value("state").toObject();
       if(relayError.isEmpty()&&relay.value("state").toObject().value("bestblockhash")==native.value("bestblockhash")&&
          relay.contains("live_audits")){
        auto combined=confirmed;combined.insert("live_audits",relay.value("live_audits"));
        if(relay.contains("gateway_audit_backlog"))
         combined.insert("gateway_audit_backlog",relay.value("gateway_audit_backlog"));
        if(pgn::wallet::validateAuditActivity(combined,native.value("genesis").toString(),height,64,watched).isEmpty())
         confirmed=std::move(combined);
       }
       done(std::move(confirmed),{});
      });
    });
  }else if(gatewayStatus)gatewayStatus->readAuditActivity(height,hash,watched,std::move(done));
  else done({},QStringLiteral("Verified audit activity is unavailable"));
 },[networkWork,goldOnlyTestnet](const QJsonArray& rows,QWidget* surface){
  if(goldOnlyTestnet)networkWork->observeAuditRows(rows);
  return networkWork->auditProjection(rows,surface);
 });
 animation->observeTicketSeries([homeFeed](const auto& tip,const auto& blocks){homeFeed->receiveTickets(blocks);});
 if(goldOnlyTestnet)animation->keepTicketSeries(pgn::app::mutableDataRoot(root)+"/runtime/ticket-curve.json",installedGenesis);
 if(goldOnlyTestnet)animation->setTicketSeriesReader([&inspectWallet,useLocalCore,gatewayStatus](int offset,int limit,auto done){
  if(useLocalCore){
   if(auto* runtime=pgn::ui::walletNetworkRuntime(inspectWallet)){
    runtime->readTicketSeries(offset,limit,std::move(done));return;
   }
  }else if(gatewayStatus){
   gatewayStatus->readTicketSeries(offset,limit,std::move(done));return;
  }
  done({},QStringLiteral("Waiting for the ticket series source"));
 });
 if(networkPower){
  animation->setPowerReader([feed=QPointer<pgn::ui::NetworkPowerFeed>(networkPower)](const std::vector<qint64>& times){
   return feed?feed->at(times):std::vector<std::optional<double>>(times.size());});
  networkPower->changed=[before=networkPower->changed,graph=QPointer<pgn::ui::AuditAnimationView>(animation)]{if(before)before();if(graph)graph->powerChanged();};
 }
 showRecordBlocks=[animation=QPointer<pgn::ui::AuditAnimationView>(animation)](const QJsonArray& records){if(animation)animation->setRecordBlocks(records);};
 networkWork->onAtlasProjectionChanged=[animation]{animation->reproject();};animation->onAtlasCommand=[networkWork](const QJsonObject& command){networkWork->atlasCommand(command);};networkWork->setAuditAnimation(animation);networkWork->graphStep=[graph=QPointer<pgn::ui::AuditAnimationView>(animation)]{return graph?graph->loadingStep():QString{};};auditAnimation=animation;}
#endif
 bookings->onSelect=[tabs,community](const QString& id){tabs->setCurrentWidget(community);pgn::ui::selectCommunityBooking(community,id);};
  bookings->onMining=[tabs,miningPage]{tabs->setCurrentWidget(miningPage);};
 auto* lensGraph=pgn::ui::createNumberLensCanvas();
 pgn::ui::bindObservationCatalog(lensGraph,pgn::app::mutableDataRoot(root)+"/runtime/prototype-observations.sqlite");
 pgn::ui::bindNativeCatalog(lensGraph,pgn::app::mutableDataRoot(root)+"/runtime/scientific-history.sqlite");
 // Read the existing ALL archive once even if SSH/control never connects.
 // This display-only publication cannot open a run or satisfy SOURCE gates.
  pgn::ui::loadNativeArchiveIndex(pgn::app::mutableDataRoot(root)+"/runtime/scientific-history.sqlite",window,[canvas,lensGraph,miningResults](const QJsonObject& packet){
  pgn::ui::presentNativeIndex(canvas,packet);pgn::ui::presentNativeIndex(lensGraph,packet);
   pgn::ui::presentMiningResultsIndex(miningResults,packet);
 });
 auto* lensArchive=pgn::ui::createArchiveBrowser(root,lensGraph);
 inspectArchive=lensArchive->findChild<QWidget*>("pgn-native-archive-view");
 auto* lens=new QWidget;
 auto* lensBox=new QVBoxLayout(lens);lensBox->setContentsMargins(0,0,0,0);lensBox->setSpacing(0);
 pgn::ui::NumberLensSources lensSources;
 lensSources.atlas=[lightStatus,&inspectWallet](const QString& start,const QString& end,int bins,pgn::ui::NumberLensReply consume){
  if(lightStatus)lightStatus->readTicketAtlas(start,end,bins,std::move(consume));
  else pgn::ui::readWalletTicketAtlas(inspectWallet,start,end,bins,std::move(consume));
 };
 // Revealed reports of the current chain: Full Node reads its own Core, Light Miner the gateway.
 lensSources.fullNode=useLocalCore;
 lensSources.disclosures=[lightStatus,&inspectWallet,useLocalCore,installedGenesis](pgn::ui::NumberLensReply consume,std::function<void(int,int)> progress){
  if(!useLocalCore&&!lightStatus){consume({},QStringLiteral("Revealed reports need a full node or the network gateway."));return;}
  pgn::wallet::readDisclosedReports(installedGenesis,useLocalCore?QStringLiteral("full_node"):QStringLiteral("light_gateway"),
   [lightStatus,&inspectWallet,useLocalCore](int offset,pgn::wallet::DisclosedPageReply reply){
    if(useLocalCore)pgn::ui::readWalletPublicTicketView(inspectWallet,offset,std::move(reply));
    else lightStatus->readWorkView(QStringLiteral("tickets"),offset,100,{},std::move(reply));
   },std::move(consume),std::move(progress));
 };
 // Extremes per ticket: this machine's own reports in both modes; the gaps published in blocks on a full node.
 lensSources.genesis=installedGenesis;
 lensSources.minerState=QDir(pgn::app::mutableDataRoot(root)).filePath("light-worker");
 if(useLocalCore){
  lensSources.corpusFolder=pgn::app::mutableDataRoot(root)+"/runtime/number-lens-corpus";
  lensSources.ownPage=[&inspectWallet](int offset,pgn::ui::NumberLensReply reply){pgn::ui::readWalletPublicTicketView(inspectWallet,offset,std::move(reply));};
  lensSources.blocks=pgn::wallet::lazyCoreBlockSource([&inspectWallet]{return pgn::ui::walletNetworkRuntime(inspectWallet);});
  lensSources.gapFile=pgn::app::mutableDataRoot(root)+"/runtime/published-gaps.bin";
 }
 auto* lensViews=pgn::ui::createNumberLensViews(std::move(lensSources));
 if(lensViews){lensBox->addWidget(lensViews);lensGraph->setParent(lens);lensGraph->hide();}
 else lensBox->addWidget(lensGraph);
 tabs->addTab(lens,"Number lens");
 auto* benchmark=pgn::ui::createBenchmarkView(root);tabs->addTab(benchmark,"Benchmark");
 // Removed inherited navigation does not erase the underlying PGN tools.
 // Persistent nonmodal dialogs preserve selections/history across closing.
 QPointer<pgn::ui::HorizonRoleSelector> roleSelector;
 std::function<bool(pgn::app::HorizonRole)> restartInRole;
 if(goldOnlyTestnet){
  roleNotice=new QLabel(shell);roleNotice->setTextFormat(Qt::PlainText);roleNotice->setWordWrap(true);
  roleNotice->setObjectName("pgn-startup-role-notice");
  roleNotice->setStyleSheet("QLabel{background:#101c21;color:#ffbd69;padding:6px 14px;}");
  topBox->addWidget(roleSelector=new pgn::ui::HorizonRoleSelector(startupRole,
      restartInRole=[&window,&roleNotice,roleTransition,closeOwned,&captureMiningUpdate,pendingUpdateResume](pgn::app::HorizonRole role){
       if(window.property("pgn_closing").toBool()||window.property("pgn_update_shutdown").toBool())return false;
       const auto epoch=window.property("pgn_worker_close_epoch").toULongLong();
       if(!roleTransition->stage(role,epoch))return false;
       // A mode change restarts Horizon like an update: the devices that were mining start again
       // by themselves in the new mode (Robert had to switch his GPU back on, 7 December).
       try{const auto choices=captureMiningUpdate?captureMiningUpdate():QJsonArray{};pgn::update::saveMiningUpdateResume(window.property("pgn_update_data_root").toString(),window.property("pgn_update_genesis").toString(),choices);*pendingUpdateResume=choices;window.setProperty("pgn_update_abort_resume_ready",true);}
       catch(const std::exception&){
        // The switch goes on, but the user is told instead of finding the devices off (code audit M5).
        if(roleNotice){roleNotice->setText(QStringLiteral("Horizon could not save which devices were mining. Switch them on again after the restart."));roleNotice->show();}
       }
       QTimer::singleShot(0,&window,closeOwned);
       return true;
      },roleNotice,top));
  if(useLocalCore&&issuerFreeChain)roleSelector->lightMinerLimitDirectory=ownedGatewayDirectory;
  if(useLocalCore)roleSelector->readCorePeers=[&inspectWallet](std::function<void(QJsonArray)> done){
   auto* core=pgn::ui::walletNetworkRuntime(inspectWallet);
   if(!core)return done({});
   core->readPeerSnapshot([done=std::move(done)](QJsonArray peers,QString){done(peers);});
  };
  // A Light Miner's full node is the one Horizon reads; its waits are measured like the miner's own.
  if(lightStatus)lightStatus->onExchange=[roleSelector](const pgn::ui::GatewayExchange& exchange){
   if(roleSelector)roleSelector->recordGatewayExchange(exchange);
  };
  // Beta 136: the word for the whole network, from /v1/network-index of the same full node once a minute and when
  // the four cards open. A full node that adds the word to the status Horizon reads every 20 s spares that read.
  if(gatewayStatus){
   gatewayStatus->onNetworkSummary=[roleSelector](QJsonObject summary){if(roleSelector)roleSelector->setNetworkSummary(summary);};
    const auto readIndex=[roleSelector,status=QPointer<pgn::app::HorizonLightStatus>(gatewayStatus),busy=std::make_shared<bool>(false),homeFeed]{
    if(!status||!roleSelector||*busy)return;
    *busy=true;
     status->readNetworkIndex([roleSelector,busy,homeFeed](QJsonObject index){
     *busy=false;
      if(roleSelector){roleSelector->setNetworkIndex(index);homeFeed->networkIndex(index);}
    });
   };
   roleSelector->refreshNetworkIndex=readIndex;
   const auto readWord=[roleSelector]{if(roleSelector)roleSelector->refreshNetworkWord();};
   auto* indexTimer=new QTimer(roleSelector);indexTimer->setObjectName("pgn-index-clock");indexTimer->setInterval(60000);indexTimer->setTimerType(Qt::CoarseTimer);
   QObject::connect(indexTimer,&QTimer::timeout,roleSelector.data(),readWord);indexTimer->start();
   QTimer::singleShot(5000,roleSelector.data(),readWord);
  }
 }
 auto* portableProfile=goldOnlyTestnet?new pgn::app::PortableSocialProfile(
     installedGenesis,applicationDirectory,pgn::app::mutableDataRoot(root),&window):nullptr;
 auto* toolsButton=pgn::ui::createPublicProfileButton(top,portableProfile);topBox->addWidget(toolsButton);
 // Alex 20 Dec 2026 (Robert): the assistant's "every opening" choice, changeable at any time from the profile badge.
 if(auto* everyOpening=pgn::ui::addProfileToggle(toolsButton,"Start mining every time Horizon opens",
      QSettings().value(pgn::app::first_run_key::mineAtEveryOpening,false).toBool())){
  everyOpening->setObjectName("pgn-profile-every-opening");
  everyOpening->setToolTip("The cards that were mining when Horizon closed start again when it opens.");
  QObject::connect(everyOpening,&QAbstractButton::toggled,everyOpening,[](bool on){
   QSettings settings;settings.setValue(pgn::app::first_run_key::mineAtEveryOpening,on);settings.sync();});
  if(auto* menu=toolsButton->menu())QObject::connect(menu,&QMenu::aboutToShow,everyOpening,[everyOpening]{
   const QSignalBlocker quiet(everyOpening);
   everyOpening->setChecked(QSettings().value(pgn::app::first_run_key::mineAtEveryOpening,false).toBool());});
 }
 const auto addTool=[&](const QString& title,QWidget* contents){auto* dialog=new QDialog(&window);dialog->setWindowTitle(title);dialog->resize(1180,820);
  auto* layout=new QVBoxLayout(dialog);layout->setContentsMargins(0,0,0,0);layout->addWidget(contents);
  pgn::ui::addProfileTool(toolsButton,title,[dialog]{dialog->show();dialog->raise();dialog->activateWindow();});};
 auto* engineConfiguration=pgn::ui::createEngineConfigurationView(root);addTool("Engine configuration",engineConfiguration);
 inspectEngineConfiguration=engineConfiguration;
 // Alex, 23 Dec 2026: a node that no longer answers can be restarted from here, right under Engine configuration.
 if(useLocalCore){
  const auto restartNode=std::make_shared<QPointer<QPushButton>>();
  *restartNode=pgn::ui::addProfileTool(toolsButton,"Restart node",[&window,&inspectWallet,restartNode]{
   if(!inspectWallet||!*restartNode||window.property("pgn_closing").toBool())return;
   if(QMessageBox::question(&window,"Restart node","Restart the node of this computer?\nIt stops cleanly, then starts again. Mining pauses until it is back.",
       QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes||!*restartNode)return;
   (*restartNode)->setEnabled(false);(*restartNode)->setToolTip({});(*restartNode)->setText("Restarting node…");
   pgn::ui::restartWalletCore(inspectWallet,[alive=QPointer<QWidget>(&window),restartNode,inspectWallet](QString error){
    pgn::ui::followRestartedNode(*restartNode,alive,inspectWallet,error);});
  });
 }
 addTool("Scientific archive · exact source records",lensArchive);
 // CPU inventory is observational. A discovered host cannot start work through this probe.
 auto cpuEndpoints=std::make_shared<QList<pgn::mining::CpuInventoryEndpoint>>();
 QFile cpuInventoryProfile(pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/cpu-inventory.json");
 if(testnetMode&&cpuInventoryProfile.open(QIODevice::ReadOnly)&&cpuInventoryProfile.size()<=32768){
  const auto endpoints=QJsonDocument::fromJson(cpuInventoryProfile.readAll()).object().value("endpoints").toArray();
  if(endpoints.size()<=8)for(const auto& entry:endpoints){const auto object=entry.toObject();pgn::mining::CpuInventoryEndpoint endpoint;
   endpoint.program=object.value("program").toString();endpoint.expectedHost=object.value("expected_host").toString();
   for(const auto& argument:object.value("arguments").toArray())endpoint.arguments.append(argument.toString());
   if(!endpoint.program.isEmpty()&&endpoint.arguments.size()<=32)cpuEndpoints->append(endpoint);
  }
 }
 if(cpuEndpoints->isEmpty()){
  const QString localProbe=QCoreApplication::applicationDirPath()+"/EngineRuntime/cpu/_internal/native/horizon-cpu-inventory"
#ifdef _WIN32
   ".exe"
#endif
   ;
  if(QFileInfo::exists(localProbe))cpuEndpoints->append({localProbe,{"--inventory"},{}});
 }
 cpuInventoryProfile.close();
 auto* cpuFleet=new pgn::mining::CpuNormalResources(&window);
 *gatewayStillUsed=[cpu=QPointer(cpuFleet)]{return cpu&&!cpu->allStopped();};
 try{*pendingUpdateResume=pgn::update::takeMiningUpdateResume(pgn::app::mutableDataRoot(root),installedGenesis,
     startupArguments.contains("--update-healthcheck")||startupArguments.contains("--resume-mining"));}
 catch(const std::exception& error){window.setProperty("pgn_update_resume_error",QString::fromUtf8(error.what()));}
 // Mining that was requested when Horizon was cut off (crash, power cut, killed
 // process) resumes like after an update. A user Stop or a normal close leaves no marker.
 const auto interruptedMining=pendingUpdateResume->isEmpty()?
     pgn::update::interruptedMiningRequest(pgn::app::mutableDataRoot(root),installedGenesis):QJsonArray{};
 const bool resumeAfterInterruption=!interruptedMining.isEmpty();
 *pendingUpdateResume=pgn::update::miningChoicesAtLaunch(*pendingUpdateResume,interruptedMining);
 if(resumeAfterInterruption)pgn::diagnostics::recordEvent("mining_resume_after_interruption",{{"devices",*pendingUpdateResume}});
 // Alex 20 Dec 2026 (Robert): with "Start mining every time Horizon opens", the devices that mined at the last
 // normal close start again through the same resume path as after an update. Consumed at every launch.
 {QJsonArray opening;
  try{opening=pgn::app::takeMiningAtOpening(pgn::app::mutableDataRoot(root),installedGenesis,
       QSettings().value(pgn::app::first_run_key::mineAtEveryOpening,false).toBool());}
  catch(const std::exception& error){window.setProperty("pgn_opening_resume_error",QString::fromUtf8(error.what()));}
  if(pendingUpdateResume->isEmpty()&&!opening.isEmpty()){
   *pendingUpdateResume=opening;pgn::diagnostics::recordEvent("mining_resume_at_opening",{{"devices",opening}});}}
 captureMiningUpdate=[canvas,cpuFleet,pendingUpdateResume]{
  return pgn::ui::captureMiningUpdateChoices(*pendingUpdateResume,cpuFleet->updateResumeChoices(),
      canvas->property("pgn_update_gpu_intents").toJsonObject());
 };
 // After every applied mining request: the marker holds exactly what is requested now.
 // First start: "Start mining as soon as Horizon is ready" (app/horizon_first_run.h). The wish
 // ends with the first mining request, whoever makes it: Horizon never insists against the user.
 const auto firstRunMining=std::make_shared<pgn::app::FirstRunAutoMining>(QSettings());
 const auto recordMiningRequested=[&captureMiningUpdate,firstRunMining,data=pgn::app::mutableDataRoot(root),installedGenesis](const char* by){
  {QSettings settings;firstRunMining->settle(settings);settings.remove(pgn::app::first_run_key::miningAtClose);}
  try{pgn::update::recordMiningRequested(data,installedGenesis,captureMiningUpdate?captureMiningUpdate():QJsonArray{});}
  catch(const std::exception& error){
   pgn::diagnostics::recordEvent("mining_request_marker_error",{{"by",by},{"error",QString::fromUtf8(error.what())}});
  }
 };
 const bool localCpuOnly=!QFileInfo::exists(pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/cpu-controllers.json");
 const auto discoverCpus=[cpuEndpoints,canvas,pgn,cpuFleet,localCpuOnly,root,installedGenesis,&window]{
  for(const auto& endpoint:*cpuEndpoints)pgn::mining::probeCpuInventory(endpoint,&window,
   [canvas,pgn,cpuFleet,localCpuOnly,root,installedGenesis](const QJsonObject& inventory){
    pgn::ui::presentCpuInventory(canvas,inventory);pgn->present(pgn::ui::miningCardStates(canvas));
    if(localCpuOnly){
     const auto host=inventory.value("host").toString();
     const auto program=QCoreApplication::applicationDirPath()+"/EngineRuntime/cpu/horizon-cpu-controller"
#ifdef _WIN32
      ".exe"
#endif
      ;
     const auto engineState=pgn::wallet::normalEngineStateDirectory(root,installedGenesis);
     if(QFileInfo::exists(program)&&!engineState.isEmpty()){pgn::mining::CpuControlEndpoint control;control.program=program;control.host=host;control.deviceId="CPU/"+host.toUpper()+"/"+QString::number(inventory.value("processor_group").toInt());control.arguments={"--workspace",engineState+"/cpu-controller/"+QString::number(inventory.value("processor_group").toInt()),"--piece-positions","100000000"};cpuFleet->add(control);}
    }
   },
   [canvas](const QString& error){canvas->setProperty("pgn_cpu_inventory_error",error);});
 };
 QTimer::singleShot(0,&window,discoverCpus);
 auto* cpuDiscoveryTimer=new QTimer(&window);cpuDiscoveryTimer->setObjectName("pgn-cpu-discovery");cpuDiscoveryTimer->setInterval(300000);
 QObject::connect(cpuDiscoveryTimer,&QTimer::timeout,&window,discoverCpus);cpuDiscoveryTimer->start();
 cpuFleet->onTelemetry=[canvas,pgn,ticketProgressRail,benchmark](const QString& device,const QJsonObject& inventory,const QJsonObject& status,bool connected){pgn::ui::presentBenchmarkCpuController(benchmark,device,status,connected);pgn::ui::presentCpuController(canvas,inventory,status,connected);ticketProgressRail->presentResourceActivity(device,status,connected);pgn->present(pgn::ui::miningCardStates(canvas));};
 cpuFleet->onControl=[canvas,pgn](const QString& device,const QString& request,bool applied,const QString& detail){pgn::ui::resolveDeviceControl(canvas,device,request,applied,detail);pgn->present(pgn::ui::miningCardStates(canvas));};
 cpuFleet->onCloseReady=[&window,closeOwned,cpuFleet]{
  const auto epoch=window.property("pgn_worker_close_epoch").toULongLong();
  QTimer::singleShot(0,&window,[&window,closeOwned,cpuFleet,epoch]{if(epoch==window.property("pgn_worker_close_epoch").toULongLong()&&window.property("pgn_closing").toBool()&&cpuFleet->allStopped())closeOwned();});
 };
 new pgn::ui::MiningWorkerCloseGuard(&window,[cpuFleet,&window]{window.setProperty("pgn_closing",true);return cpuFleet->requestClose();});
 QFile cpuControllers(pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/cpu-controllers.json");
 if(testnetMode&&cpuControllers.open(QIODevice::ReadOnly)&&cpuControllers.size()<=32768){
  const auto endpoints=QJsonDocument::fromJson(cpuControllers.readAll()).object().value("endpoints").toArray();
  if(endpoints.size()<=8)for(const auto& value:endpoints){const auto item=value.toObject();pgn::mining::CpuControlEndpoint endpoint;
   endpoint.deviceId=item.value("device_id").toString();endpoint.host=item.value("host").toString();endpoint.program=item.value("program").toString();
   for(const auto& argument:item.value("arguments").toArray())endpoint.arguments.append(argument.toString());
   if(!endpoint.program.isEmpty()&&endpoint.arguments.size()<=32)cpuFleet->add(endpoint);
  }
 }
 cpuControllers.close();
 auto* miningWorkspace=new QWidget;auto* miningBox=new QVBoxLayout(miningWorkspace);miningBox->setContentsMargins(0,0,0,0);miningBox->setSpacing(0);
 miningBox->addWidget(tabs,1);
 auto* major=new QStackedWidget;major->setObjectName("pgn-primary-workspaces");major->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);major->addWidget(miningWorkspace);
  markStartup(4,"Opening the wallet connection and device controls");
  // The leaderboard is built later; it learns the mining address through this hook.
  auto ownMiningAddress=std::make_shared<std::function<void(QString)>>();
  const auto attachAuditIdentity=[canvas,toolsButton,installedGenesis,portableProfile,ownMiningAddress,
                                  workView=QPointer<pgn::ui::NetworkWorkView>(networkWork)](const QJsonObject& identityData){
  const auto address=identityData.value("address").toString(),genesis=identityData.value("genesis").toString();
   if(address.isEmpty()||genesis.isEmpty()||genesis!=installedGenesis)return;
  toolsButton->setProperty("pgn_public_mining_genesis",genesis);pgn::ui::presentPublicAuditIdentity(toolsButton,address);
   if(workView)workView->setMiningIdentity(genesis,toolsButton->property("pgn_public_audit_address").toString());
   if(*ownMiningAddress)(*ownMiningAddress)(toolsButton->property("pgn_public_audit_address").toString());
  canvas->setProperty("pgn_cpu_audit_network_status","CPU qualification belongs to the normal ticket cycle; standalone audit allocation is disabled");
   if(portableProfile&&!toolsButton->property("pgn_public_audit_address").toString().isEmpty())portableProfile->prepareExisting();
 };
  pgn::ui::WalletAccountRequest protectedWallet;
  const auto pairedWallet=pairedExecutor?pairedExecutor->wallet(installedGenesis):std::nullopt;
  // Keep the native consent route local once a protected wallet has been seen,
  // even if its key becomes temporarily unavailable before consent is requested.
  const auto protectedWalletSeen=std::make_shared<bool>(false);
  const auto hasProtectedWallet=[goldOnlyTestnet,protectedWalletSeen,paired=pairedWallet.has_value(),keyFile=QDir(lightState).filePath(
#ifdef Q_OS_WIN
      "work-key.dpapi"
#else
      "work-key.secret-ref"
#endif
  )]{
   const bool present=goldOnlyTestnet&&(paired||QFileInfo(keyFile).isFile());
   if(present)*protectedWalletSeen=true;
   return present;
  };
  const bool protectedAtStartup=hasProtectedWallet();
  const auto presentWalletIdentity=[toolsButton,installedGenesis,attachAuditIdentity]
      (const QJsonValue& value,const QString& error){
   if(error.isEmpty()&&value.isString()&&toolsButton->property("pgn_public_audit_address").toString().isEmpty())
    attachAuditIdentity(QJsonObject{{"address",value.toString()},{"genesis",installedGenesis}});
  };
  if(goldOnlyTestnet){
   auto* wallet=new pgn::app::HorizonLightWallet(&window,root,lightState,installedGenesis,lightEnvironment,pairedWallet);
   if(issuerFreeChain&&useLocalCore)
    wallet->prepareEnvironment=[ownedGatewayDirectory,installedGenesis](QProcessEnvironment& environment){
     (void)pgn::app::preferOwnedGoldWork(environment,ownedGatewayDirectory,installedGenesis);
    };
   if(peerLightMiner)
    wallet->prepareEnvironment=[lightGatewayDirectory,installedGenesis](QProcessEnvironment& environment){
     (void)pgn::app::preferLightGateway(environment,lightGatewayDirectory,installedGenesis);
    };
   if(lightStatus){
    const auto previous=std::move(lightStatus->onHead);
    lightStatus->onHead=[previous,wallet](qint64 height,const QString& tip){
     if(previous)previous(height,tip);
     wallet->observeHead(tip);
    };
   }
   protectedWallet=[wallet,useLocalCore,presentWalletIdentity]
      (const QString& method,const QJsonArray& args,auto consume){
    if(!useLocalCore&&method=="getnewaddress"){
     wallet->request(method,args,[presentWalletIdentity,consume=std::move(consume)](QJsonValue value,QString error){
      presentWalletIdentity(value,error);
      consume(std::move(value),std::move(error));
     });
     return;
    }
    wallet->request(method,args,std::move(consume));
   };
   new pgn::ui::MiningWorkerCloseGuard(&window,[wallet,closeOwned]{
    return wallet->finishBeforeClose(closeOwned);
   });
  }
  if(useLocalCore)inspectWallet=pgn::ui::createWalletCoreView(root,[canvas,miningResults,networkObservation,displayNetwork,gatewayStatus](const auto& observation){
   *networkObservation=observation;displayNetwork();
    if(gatewayStatus)gatewayStatus->observeNativeHead(observation?observation->height:-1,
        observation?observation->tipHash:QString{});
    pgn::ui::observeMiningNetworkTip(miningResults,observation?observation->genesis:QString{},
        observation?observation->tipHash:QString{},observation?observation->height:-1);
  pgn::ui::presentNetwork(canvas,observation);
 },testnetMode,protectedWallet,protectedAtStartup);
  else{
   auto* hub=new pgn::ui::NetworkMetricsHub([lightStatus](int span,auto consume){
    if(lightStatus)lightStatus->readNetworkHistory(span,std::move(consume));
    else consume({},QStringLiteral("Verified network history is unavailable"));
   },&window);
   if(networkPower)hub->readPower=[networkPower](const std::vector<qint64>& times){return networkPower->at(times);};
   if(networkPower)hub->powerRevision=[networkPower]{return networkPower->revision();};
   inspectWallet=pgn::ui::createLightWalletAccountView(protectedWallet,hub,testnetMode);
   if(lightStatus){
    const auto miningHead=std::move(lightStatus->onHead);
    lightStatus->onHead=[miningHead,hub,installedGenesis](qint64 height,const QString& tip){
     if(miningHead)miningHead(height,tip);
     hub->observeTip(installedGenesis,tip,height);
    };
   }
   displayNetwork();
  }
  if(useLocalCore){
   if(auto* hub=pgn::ui::walletNetworkMetrics(inspectWallet);hub&&networkPower){hub->readPower=[networkPower](const std::vector<qint64>& times){return networkPower->at(times);};hub->powerRevision=[networkPower]{return networkPower->revision();};}
   if(roleSelector)pgn::ui::bindWalletPeerNetworkPlaces(inspectWallet,[roleSelector]{
    return roleSelector?roleSelector->networkLightPlaces():QString{};
   });
   if(goldOnlyTestnet)(new pgn::app::HorizonGoldGateway(&window,inspectWallet,root,
        QDir(pgn::app::mutableDataRoot(root)).filePath("runtime/gold-gateway"),installedGenesis,lightState))->keepWhile(keepGateway);
   auto snapshot=std::make_shared<QJsonObject>();
   const auto refreshBacklog=[gatewayStatus,snapshot,networkObservation,view=QPointer<QWidget>(miningResults),
                              wallet=QPointer<QWidget>(inspectWallet)]{
    if(!gatewayStatus||snapshot->isEmpty())return;
    const auto height=snapshot->value("height").toInteger(-1);
    const auto tip=snapshot->value("bestblockhash").toString();
    const auto matchesTip=[snapshot,networkObservation,height,tip]{
     const auto& anchor=*networkObservation;
     return anchor&&anchor->freshAt(QDateTime::currentDateTimeUtc())&&anchor->height==height&&anchor->tipHash==tip&&
         snapshot->value("height").toInteger(-1)==height&&snapshot->value("bestblockhash")==tip;
    };
    if(!matchesTip())return;
    gatewayStatus->readAuditBacklog(height,tip,[snapshot,view,wallet,tip,matchesTip](QJsonObject backlog){
     if(!view||!matchesTip())return;
     snapshot->insert("gateway_audit_backlog",backlog.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(backlog));
     pgn::ui::presentMiningNetworkMetrics(view,*snapshot,snapshot->value("genesis").toString());
     const auto recent=backlog.value("gateway_recent_search");
     if(wallet&&recent.isObject())pgn::ui::observeWalletGatewaySearch(wallet,tip,recent.toObject());
    });
   };
   pgn::ui::bindWalletNetworkMetrics(inspectWallet,miningResults,
     [miningResults,networkObservation,snapshot,gatewayStatus,refreshBacklog,homeFeed](const QJsonObject& metrics,const QString& error){
      const auto& anchor=*networkObservation;
      const bool usable=error.isEmpty()&&anchor&&anchor->freshAt(QDateTime::currentDateTimeUtc());
      const bool sameTip=snapshot->value("bestblockhash")==metrics.value("bestblockhash")&&
          snapshot->value("height")==metrics.value("height");
      const auto backlog=sameTip?snapshot->value("gateway_audit_backlog"):QJsonValue(QJsonValue::Null);
      *snapshot=usable?metrics:QJsonObject{};
      if(usable&&gatewayStatus)snapshot->insert("gateway_audit_backlog",backlog);
      pgn::ui::presentMiningNetworkMetrics(miningResults,*snapshot,anchor?anchor->genesis:QString{});
      if(usable)homeFeed->metrics(metrics);
      // The metrics may arrive before the Core's verified head matches.
      // Retry a missing backlog on the next metrics refresh at that same tip.
      if(usable&&gatewayStatus&&!backlog.isObject())refreshBacklog();
     });
   if(gatewayStatus){
    auto* backlogClock=new QTimer(&window);backlogClock->setObjectName("pgn-audit-backlog");
    backlogClock->setInterval(20000);backlogClock->setTimerType(Qt::CoarseTimer);
    QObject::connect(backlogClock,&QTimer::timeout,&window,refreshBacklog);backlogClock->start();
   }
  }
  if(!startup.diagnostic.isEmpty()){auto* notice=new QLabel(startup.diagnostic,inspectWallet);notice->setObjectName("pgn-startup-network-notice");notice->setTextFormat(Qt::PlainText);notice->setWordWrap(true);if(auto* box=qobject_cast<QBoxLayout*>(inspectWallet->layout()))box->insertWidget(0,notice);}
  major->addWidget(inspectWallet);ticketProgressRail->bindTicketLookup([&inspectWallet](const QString& request,auto consume){pgn::ui::readWalletTicketDetails(inspectWallet,request,std::move(consume));});
  ticketProgressRail->bindAuditLookup([&inspectWallet](const QJsonArray& watched,auto consume){
   pgn::ui::readWalletAuditVerdicts(inspectWallet,watched,std::move(consume));
  });
  ticketProgressRail->bindLegacyAuditLookup([&inspectWallet](const QJsonObject& scope,auto consume){
   pgn::ui::readWalletLegacyCycleAudits(inspectWallet,scope,std::move(consume));
  });
 auto socialConnection=std::make_shared<QPointer<pgn::social::CoreSocialService>>();
 auto displayConnection=std::make_shared<QPointer<pgn::ui::SocialDisplaySession>>();
 auto lightDisplay=std::make_shared<QPointer<pgn::social::NativeDisplayResolver>>();
 auto accessConnection=std::make_shared<QPointer<pgn::ui::SocialAccessSession>>();
 pgn::social::Services socialServices;
 socialServices.readNews=[socialConnection](auto identity){return *socialConnection
    ?(*socialConnection)->services().readNews(std::move(identity)):pgn::social::news::View{};};
 socialServices.writeNews=[socialConnection](auto identity,auto request,auto done){
    if(*socialConnection)(*socialConnection)->services().writeNews(std::move(identity),std::move(request),std::move(done));
    else done("Waiting for the verified wallet connection. Your draft is kept here.");};
 socialServices.refreshNews=[socialConnection](auto identity,auto done){
    if(*socialConnection)(*socialConnection)->services().refreshNews(std::move(identity),std::move(done));
    else done("Waiting for the verified Social connection.");};
 socialServices.read=[socialConnection,displayConnection,lightDisplay,accessConnection](auto request,auto done){
  if(!*socialConnection){done({},"Waiting for the verified wallet connection.");return;}
  (*socialConnection)->services().read(std::move(request),[displayConnection,lightDisplay,accessConnection,done](auto snapshot,QString error){
   const auto decorated=[accessConnection,done](auto snapshot,QString error){if(error.isEmpty()&&*accessConnection)(*accessConnection)->decorate(snapshot);done(std::move(snapshot),error);};
   if(error.isEmpty()&&*displayConnection)(*displayConnection)->decorate(std::move(snapshot),decorated);
   else if(error.isEmpty()&&*lightDisplay)(*lightDisplay)->decorate(std::move(snapshot),decorated);
   else decorated(std::move(snapshot),error);
  });
 };
 socialServices.readAccess=[accessConnection](auto request,auto done){if(*accessConnection)(*accessConnection)->read(std::move(request),std::move(done));else done({},"Waiting for the verified community account.");};
 socialServices.manage=[accessConnection](auto request,auto done){if(*accessConnection)(*accessConnection)->manage(request,std::move(done));else done({request.identity,request.community,request.channel,request.requestId,pgn::social::AccessOutcome::Unavailable,"Wallet connection changed; action retained.",{}});};
 socialServices.publicNameLink=[displayConnection,inspectWallet,toolsButton](pgn::social::Identity identity,QStringList keys){
  if(!*displayConnection)return;
  if(!keys.value(0).isEmpty()){(*displayConnection)->open(keys.value(0));return;}
  const auto address=toolsButton->property("pgn_public_audit_address").toString();
  if(address.isEmpty()||toolsButton->property("pgn_public_mining_genesis").toString()!=identity.genesis){(*displayConnection)->open();return;}
  // Use the already configured mining identity, then verify its exact script
  // through Core. This is not a username lookup or a new authority grant.
  const QPointer<pgn::ui::SocialDisplaySession> target=*displayConnection;
  pgn::ui::requestWalletDisplayLink(inspectWallet,"validateaddress",{address},[displayConnection,target](QJsonValue value,QString error){if(!target||*displayConnection!=target)return;const auto object=value.toObject();if(error.isEmpty()&&object["isvalid"]==true)target->open(object["scriptPubKey"].toString());else target->open();});
 };
 // Roles, channels, sanctions, removed messages: signed by the wallet like a message, judged by every Horizon.
 socialServices.govern=[socialConnection](auto request,auto done){if(*socialConnection)(*socialConnection)->services().govern(std::move(request),std::move(done));else done({request.identity,request.requestId,false,"The chat is not connected yet.",{}});};
 socialServices.sendChat=[socialConnection](auto request,auto done){if(*socialConnection)(*socialConnection)->services().sendChat(std::move(request),std::move(done));else done({request.identity,request.channel,request.requestId,pgn::social::SendOutcome::Uncertain,{},"Wallet connection changed; draft retained."});};
 const auto socialRoot=pgn::app::mutableDataRoot(root)+"/social";
 socialServices.setFace=[socialConnection](auto request,auto done){if(*socialConnection)(*socialConnection)->services().setFace(std::move(request),std::move(done));else done({request.identity,request.requestId,false,"The chat is not connected yet."});};
 // A link's preview: the page of a link the member writes is read once, on this computer, for the listed sites only
 // (ui/social_link_page.h); the readers of the message never contact the site.
 {const QPointer<pgn::ui::SocialLinkFetcher> linkFetcher(new pgn::ui::SocialLinkFetcher(pgn::ui::linkNetwork(new QNetworkAccessManager(qApp)),pgn::ui::SocialLinkFetcher::DeadlineMs,qApp));
  socialServices.linkPreview=[linkFetcher](QString url,auto done){if(linkFetcher)linkFetcher->fetch(url,std::move(done));else done(std::nullopt);};
  socialServices.linkPreviewStop=[linkFetcher]{if(linkFetcher)linkFetcher->stop();};}
 auto* social=new pgn::ui::SocialView(socialRoot+"/drafts.json",std::move(socialServices));
 // The profile picture of the chat, chosen from the profile window (Alex, 23 Dec 2026): shown in this corner, in the
 // conversation and in the members column, on every computer that shares this chat identity.
 pgn::ui::addProfilePictureTool(toolsButton,[weak=QPointer<pgn::ui::SocialView>(social)](QByteArray jpeg,bool remove,auto done){
  if(weak)weak->publishProfilePicture(std::move(jpeg),remove,std::move(done));
  else done(false,"The chat connection changed.");});
 if(roleSelector)roleSelector->networkOwnName=[weak=QPointer<pgn::ui::SocialView>(social)]{return weak?weak->ownName():QString{};};
 if(roleSelector)roleSelector->networkNodeName=[weak=QPointer<pgn::ui::SocialView>(social)](const QString& end){
  if(!weak||end.size()<8)return QString{};
  const auto names=weak->property("pgn_miner_names").toHash();
  for(auto it=names.cbegin();it!=names.cend();++it)if(it.key().endsWith(end))return it.value().toString();
  return QString{};};
 // Something new for this user in the Chat: a dot in the corner of SOCIAL, gone once read (Alex, 10 Dec 2026).
 social->unreadTotalChanged=[socialButton,socialNotification](int count){
   pgn::ui::showNotification(socialButton,socialNotification,count,"Chat and miner ranking. Alt+S opens Social.",count==1?"message":"messages");};
 *ownMiningAddress=[weak=QPointer<pgn::ui::SocialView>(social)](QString address){if(weak)weak->setOwnMiningAddress(address);};
 if(toolsButton->property("pgn_public_mining_genesis").toString()==installedGenesis)
  (*ownMiningAddress)(toolsButton->property("pgn_public_audit_address").toString());
 // Network > Blocks > Rewards: "My miner" follows the mining address, and tab 02's tickets show the best Gold merit of each
 // range (Robert, 13 Dec 2026) and the blocks each Gold found, as Rewards reads them from the coinbases. Read only.
 if(auto* explorer=inspectWallet?dynamic_cast<pgn::ui::BlockExplorerView*>(inspectWallet->findChild<QWidget*>("pgn-block-explorer")):nullptr){
  *ownMiningAddress=[social=*ownMiningAddress,weak=QPointer<pgn::ui::BlockExplorerView>(explorer)](QString address){if(social)social(address);if(weak)weak->setMiningIdentity(address);};
  if(toolsButton->property("pgn_public_mining_genesis").toString()==installedGenesis)explorer->setMiningIdentity(toolsButton->property("pgn_public_audit_address").toString());
  if(networkPower)explorer->networkPower=[networkPower](const std::vector<qint64>& times){return networkPower->at(times);};
  // The Explorer names a miner as the chat does, and measures a Gold against the world records RESULTS keeps. Read only.
  explorer->minerName=[weak=QPointer<pgn::ui::SocialView>(social)](const QString& script){return weak?weak->property("pgn_miner_names").toHash().value(script).toString():QString{};};
  // The names of the user's address book come first, and a miner is added to it from the Explorer.
  auto& contacts=pgn::wallet::AddressBook::shared(testnetMode);explorer->contactName=[&contacts](const QString& script){return contacts.nameOf(script);};
  explorer->onContact=[explorer,testnetMode](const QString& address,const QString& name){pgn::ui::openContactDialog(explorer,testnetMode,address,name);};
  contacts.watch(explorer,[explorer]{explorer->contactsChanged();});
  explorer->worldRecords=[file=pgn::app::mutableDataRoot(root)+"/testnet/record-reference.json"]{
   pgn::ui::BlockExplorerView::PublicRecords list;const auto known=pgn::science::readRecordReference(file);if(!known.valid())return list;list.readAt=QDateTime::fromString(known.observedUtc,Qt::ISODateWithMs);list.source=known.sourceUrl;
   for(auto it=known.starts.cbegin();it!=known.starts.cend();++it)if(it.value().size()>1){list.merits.insert(it.key(),pgn::ui::rewards::detail::merit(it.key(),it.value()));list.starts.insert(it.key(),it.value());}
   return list;};
  if(networkWork)explorer->readWorkList=[work=QPointer<pgn::ui::NetworkWorkView>(networkWork)](int most,qint64 held,std::function<bool()> heard,pgn::ui::BlockExplorerServices::Reply done){return work&&work->wholeListReader&&work->wholeListReader(most,held,std::move(heard),std::move(done));};
  if(networkWork&&networkWork->localPageReader)explorer->readWork=[work=QPointer<pgn::ui::NetworkWorkView>(networkWork)](int offset,pgn::ui::BlockExplorerServices::Reply done){if(work&&work->localPageReader)work->localPageReader(offset,std::move(done));else done({},"no verified node answers yet");};
  if(networkWork){
   // The merits, rosettes and Gold blocks of a page are read in one go beside the interface (Alex, 22 Dec 2026).
   networkWork->readRewardsBatch=[weak=QPointer<pgn::ui::BlockExplorerView>(explorer)](const QStringList& numbers,const QStringList& requests,std::function<void(pgn::ui::NetworkWorkView::RewardsBatch)> done){
    if(!weak){pgn::ui::NetworkWorkView::RewardsBatch none;none.read=false;done(none);return;}
    weak->readTicketsRewards(numbers,requests,[done=std::move(done)](QHash<QString,pgn::ui::rewards::RewardStore::Ticket> paid,QHash<QString,QList<qint64>> golds,bool read){
     pgn::ui::NetworkWorkView::RewardsBatch batch;batch.read=read;batch.golds=std::move(golds);
     for(auto it=paid.cbegin();it!=paid.cend();++it){pgn::ui::NetworkWorkView::TicketRewards out;out.counts=it->counts;out.goldMerit=it->goldMerit;batch.rewards.insert(it.key(),out);}
     done(batch);
    });
   };
   // A full node keeps the rosettes of every miner until they are paid (Alex, 22 Dec 2026). Read only, beside the interface.
   if(useLocalCore)networkWork->readWaitingRosettes=[weak=QPointer<pgn::ui::BlockExplorerView>(explorer),file=QDir(ownedGatewayDirectory).filePath("publications.sqlite")](const QJsonArray& leases,auto done){if(weak)weak->readWaitingRosettes(file,leases,std::move(done));};
   explorer->onRewardsRead=[work=QPointer<pgn::ui::NetworkWorkView>(networkWork)]{if(work)work->rewardsRead();};
  }
  if(networkWork)networkWork->onShown=[weak=QPointer<pgn::ui::BlockExplorerView>(explorer)]{if(weak)weak->wantRewards();};
  if(networkWork)networkWork->onChainTip=[weak=QPointer<pgn::ui::BlockExplorerView>(explorer)](int tip){if(weak)weak->followTip(tip);};
  if(networkWork)networkWork->rosettesExpected=useLocalCore;
  if(networkWork)explorer->onRewardsStep=[work=QPointer<pgn::ui::NetworkWorkView>(networkWork)](QString step){if(work)work->setRosetteStep(step);};
  // The chat's cards come from the chain's Golds on a full node: the read starts with Horizon, not with a tab.
  social->setRankedRangeAsyncReader([weak=QPointer<pgn::ui::BlockExplorerView>(explorer)](qint64 from,pgn::ui::SocialView::RankedRangeAnswer done){if(weak)weak->readBestRanges(from,std::move(done));else done({},false);});
  // The same Golds, at the same moment, give the chat its cards and the graph of tab 02 its record block: judged as the
  // card judges it, in the colour of its merit in the ranking. One block only, the current record: the next one takes
  // its place and the former is gold again (Alex, 23 Dec 2026).
   explorer->onChainGolds=[weak=QPointer<pgn::ui::SocialView>(social),showRecordBlocks](QVector<pgn::social::ChainGold> golds){
   if(showRecordBlocks){QJsonArray records;
    for(const auto& gold:golds)if(gold.judged&&std::isfinite(gold.merit)&&gold.best>=0&&gold.merit>gold.best&&gold.merit>=pgn::social::MeritRecordFloor)
     records=QJsonArray{QJsonValue(QJsonArray{gold.height,QString::number(gold.merit,'f',2),pgn::ui::leaderboardMeritColor(quint64(gold.merit*100.0),gold.merit>=40.0).name()})};
    showRecordBlocks(records);}
   if(weak)weak->setChainGolds(std::move(golds));};
  // What the Explorer and the rosettes of tab 02 showed before closing is there again before the node answers (Alex, 24 Dec 2026).
  if(goldOnlyTestnet)explorer->openKept(installedGenesis);
  explorer->wantRewards();
 }
 std::function<QString()> currentNameTip;
 if(goldOnlyTestnet)currentNameTip=[light=QPointer<pgn::app::HorizonLightStatus>(lightStatus),networkObservation,installedGenesis]{
  if(light)return light->verifiedTip();
  const auto& observation=*networkObservation;
  return observation&&observation->genesis==installedGenesis?observation->tipHash:QString{};
 };
 social->setLeaderboardTipReader(currentNameTip);
 if(auto* explorer=inspectWallet&&useLocalCore?dynamic_cast<pgn::ui::BlockExplorerView*>(inspectWallet->findChild<QWidget*>("pgn-block-explorer")):nullptr){
  social->setMinerCareerReader([weak=QPointer<pgn::ui::BlockExplorerView>(explorer)](const QString& id,const QStringList& scripts,auto done){if(weak)weak->readMinerCareer(id,scripts,std::move(done));},
   [networkWork=QPointer<pgn::ui::NetworkWorkView>(networkWork)](const QString& hash){if(networkWork&&networkWork->onOpenBlock)networkWork->onOpenBlock(hash);});
  explorer->onRewardsRead=[before=std::move(explorer->onRewardsRead),weak=QPointer<pgn::ui::SocialView>(social)]{if(before)before();if(weak)weak->readCareer();};
  explorer->wantRewards();
 }
 // The sheet of a miner is the page of the mockup on every computer; a Light Miner has no chain to count the Golds of.
 social->setMinerSheet(new pgn::ui::MinerPage,[weak=QPointer<pgn::ui::BlockExplorerView>(inspectWallet&&useLocalCore?dynamic_cast<pgn::ui::BlockExplorerView*>(inspectWallet->findChild<QWidget*>("pgn-block-explorer")):nullptr)](int above,auto done){
  if(weak)weak->readChainGolds(above,std::move(done));else done({});});
 social->setLeaderboardOwnerReader([displayConnection,lightDisplay,toolsButton,installedGenesis,portableProfile,protectedWallet](auto done){
  const auto address=toolsButton->property("pgn_public_mining_genesis").toString()==installedGenesis
    ?toolsButton->property("pgn_public_audit_address").toString():QString{};
  const auto present=[done](auto target){
   return [target,done](QString owner,QString error){
    if(!target||!error.isEmpty()){done(std::move(owner),std::move(error));return;}
    target->readActivityOwner(std::move(owner),std::move(done));
   };
  };
  if(*displayConnection)(*displayConnection)->readOwnOperator(address,present(*displayConnection));
  else if(*lightDisplay&&portableProfile&&portableProfile->configured()&&protectedWallet){
   const auto target=*lightDisplay;
   protectedWallet("socialIdentity",{},[target,lightDisplay,address,done,present](QJsonValue value,QString error){
    const auto script=value.toObject()["script"].toString();
    if(!target||target!=*lightDisplay||!error.isEmpty()||!pgn::social::hexField(script,44)){
     done({},"The protected mining identity is unavailable.");return;
    }
    target->readLightOwnOperator(address,present(target),script);
   });
  }
  else if(*lightDisplay)(*lightDisplay)->readLightOwnOperator(address,present(*lightDisplay));
  else done({},"Your verified mining profile is temporarily unavailable");
 });
 social->setLeaderboardNameReader([displayConnection,lightDisplay,currentNameTip](auto period,auto operators,auto done){
  if(*displayConnection)(*displayConnection)->readOperatorNames(std::move(period),std::move(operators),std::move(done),currentNameTip);
  else if(*lightDisplay)(*lightDisplay)->readOperatorNames(std::move(period),std::move(operators),std::move(done),currentNameTip);
  else done({},"Verified operator names are unavailable");
 });
 social->setLeaderboardCacheScope(socialRoot+"/leaderboard",installedGenesis);
 major->addWidget(social);
 auto socialBinding=std::make_shared<QString>();auto socialPreparing=std::make_shared<bool>(false);auto socialEpoch=std::make_shared<quint64>(0);
 auto syncSocial=std::make_shared<std::function<void()>>();const QPointer<pgn::ui::SocialView> socialWeak(social);
 // The protected key mines in every Gold mode, so it also signs the native side of a name link in Full Node.
 // A migrated or newly created key may appear after the Social session was bound.
 // Resolve it when consent is needed. The wallet verifies the exact script and certificate.
 const auto pairedNameWallet=[protectedWallet,protectedWalletSeen,hasProtectedWallet]{
  return (*protectedWalletSeen||hasProtectedWallet())?protectedWallet:pgn::ui::WalletAccountRequest{};
 };
 // A Full Node that does not mine has no mining address: its public name rides on an address of its own wallet
 // (label "Horizon Public Name"), read once per wallet binding (9 Dec 2026: Alex's pseudo never showed on ALEX).
 auto nodeName=std::make_shared<QPair<QString,QString>>();auto nodeNameReading=std::make_shared<bool>(false);
 *syncSocial=[homeFeed,socialConnection,displayConnection,accessConnection,socialBinding,socialPreparing,socialEpoch,socialWeak,inspectWallet,root,testnetMode,toolsButton,pairedNameWallet,portableProfile,useLocalCore,nodeName,nodeNameReading]{
  if(!socialWeak)return;const auto binding=pgn::ui::walletSocialBinding(inspectWallet);
  const auto profileSlot=portableProfile?portableProfile->binding():QString{};
  const auto wanted=binding+'|'+profileSlot;
  if(binding.isEmpty()){displayConnection->clear();accessConnection->clear();
   if(*socialConnection){(*socialConnection)->stop();(*socialConnection)->deleteLater();socialConnection->clear();socialWeak->setIdentity({});socialWeak->setProperty("pgn_social_identity",QJsonObject{});socialBinding->clear();++*socialEpoch;}return;
  }
  if(*socialBinding==wanted&&*socialConnection){if(*accessConnection&&toolsButton->property("pgn_public_mining_genesis").toString()==(*socialConnection)->identity().genesis)(*accessConnection)->ensureNative(toolsButton->property("pgn_public_audit_address").toString());if(*displayConnection&&toolsButton->property("pgn_public_mining_genesis").toString()==(*socialConnection)->identity().genesis)(*displayConnection)->ensureMiningName(toolsButton->property("pgn_public_audit_address").toString());else if(*displayConnection&&useLocalCore&&toolsButton->property("pgn_public_audit_address").toString().isEmpty()){if(nodeName->first==binding&&!nodeName->second.isEmpty())(*displayConnection)->ensureNodeName(nodeName->second);else if(!*nodeNameReading){*nodeNameReading=true;const auto genesis=(*socialConnection)->identity().genesis;pgn::ui::readWalletPublicNameIdentity(inspectWallet,[nodeName,nodeNameReading,binding,genesis](QJsonObject value,QString error){*nodeNameReading=false;if(error.isEmpty()&&value.value("genesis").toString()==genesis)*nodeName={binding,value.value("address").toString()};});}}return;}if(*socialPreparing)return;displayConnection->clear();accessConnection->clear();*socialPreparing=true;const auto e=++*socialEpoch;
  if(*socialConnection){(*socialConnection)->stop();(*socialConnection)->deleteLater();socialConnection->clear();socialWeak->setIdentity({});socialWeak->setProperty("pgn_social_identity",QJsonObject{});}
  const auto applyIdentity=[homeFeed,socialConnection,displayConnection,accessConnection,socialBinding,socialPreparing,socialEpoch,socialWeak,inspectWallet,root,wanted,binding,e,testnetMode,pairedNameWallet,portableProfile,profileSlot](QJsonObject verified,QString error){
   *socialPreparing=false;if(!socialWeak||e!=*socialEpoch||pgn::ui::walletSocialBinding(inspectWallet)!=binding||
      (portableProfile&&portableProfile->binding()!=profileSlot)||!error.isEmpty())return;
   const auto address=verified.value("address").toString(),genesis=verified.value("genesis").toString();
   const auto script=verified.value("script").toString();pgn::social::CoreSocialContext context{{genesis,script},address,QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex()),"global",testnetMode?QString("PGN Testnet"):QString("PGN Mainnet")};context.decisionsFile=pgn::app::mutableDataRoot(root)+"/social/"+genesis+"/chat-decisions.json";   // public, the same for every identity of this network
   pgn::social::CoreSocialCrypto crypto;
   crypto.sign=[inspectWallet,address,genesis,script,portableProfile,profileSlot](QByteArray message,auto done){
    if(!profileSlot.isEmpty()){
     if(portableProfile->binding()!=profileSlot){done({},"The portable profile changed.");return;}
     portableProfile->sign({genesis,script},address,std::move(message),[done](QByteArray proof,QString error){
      done(QString::fromLatin1(proof),std::move(error));
     });
     return;
    }
    pgn::ui::signWalletSocial(inspectWallet,address,genesis,script,message,[done](QJsonValue signature,QString error){done(signature.toString(),error);});
   };
   crypto.verify=[inspectWallet,genesis](QString script,QByteArray message,QString signature,auto done){pgn::ui::verifyWalletSocial(inspectWallet,genesis,script,message,signature,std::move(done));};
   pgn::social::CoreSocialRpc rpc=[inspectWallet](pgn::social::CoreSocialCall call,QJsonArray args,auto done){const auto method=call==pgn::social::CoreSocialCall::SubmitEvent?QString("submitsocialevent"):call==pgn::social::CoreSocialCall::ReadEvents?QString("getsocialevents"):QString("getsocialpeers");pgn::ui::requestWalletSocial(inspectWallet,method,args,std::move(done));};
   const auto outbox=pgn::app::mutableDataRoot(root)+"/social/"+genesis+"/"+script+"/outbox.json";
   if(socialWeak){   // each code this computer wrote with left its folder beside this one
    QSet<QString> codes;for(const auto& name:QDir(QFileInfo(outbox).absolutePath()+"/..").entryList({"0014*"},QDir::Dirs|QDir::NoDotAndDotDot))if(name.size()==44&&pgn::social::gov::memberText(name))codes.insert(name);
    socialWeak->setOwnCodes(std::move(codes));}
   auto* service=new pgn::social::CoreSocialService(std::move(context),std::move(crypto),std::move(rpc),outbox,socialWeak.data());*socialConnection=service;*socialBinding=wanted;
   // The announcements live now, newest first: the banner of Home.
   homeFeed->followNews(service->newsFeed(),[feed=service->newsFeed()]{return feed->rows();});
   service->leaderboard=[inspectWallet](pgn::social::ReadRequest request,pgn::social::Services::Reply done){QJsonArray args;if(!pgn::social::leaderboardArguments(request,args,true)){done({},"Choose all recorded activity and a valid leaderboard page.");return;}pgn::ui::requestWalletSocial(inspectWallet,"getpgnprofileleaderboard",args,[request,done](QJsonValue value,QString error){if(!error.isEmpty()){done({},error);return;}pgn::social::Snapshot snapshot;const auto failure=pgn::social::decodeLeaderboard(request,value.toObject(),snapshot,true);done(std::move(snapshot),failure);});};
   pgn::social::PublicDisplayRpc displayRpc=[inspectWallet](QString method,QJsonArray args,auto done){pgn::ui::requestWalletDisplayLink(inspectWallet,method,args,std::move(done));};
   pgn::social::NameLinkWalletSigner displaySigner=[inspectWallet,root,socialConnection,pairedNameWallet,portableProfile,profileSlot,owner=QPointer<pgn::social::CoreSocialService>(service)](pgn::social::Identity identity,pgn::social::NameLinkSide side,QString script,QByteArray source,auto done){
     const auto binding=pgn::ui::walletSocialBinding(inspectWallet);
     const auto current=[inspectWallet,socialConnection,owner,identity,binding,portableProfile,profileSlot]{return owner&&*socialConnection==owner&&owner->identity()==identity&&pgn::ui::walletSocialBinding(inspectWallet)==binding&&(!portableProfile||portableProfile->binding()==profileSlot);};
     if(!profileSlot.isEmpty()&&side==pgn::social::NameLinkSide::Social){
      if(!current()||script!=identity.subject){done({},"The portable Social profile changed.");return;}
      portableProfile->signName(identity,source,[current,done](QByteArray proof,QString error){
       if(!current()){done({},"The portable Social profile changed.");return;}
       done(QString::fromLatin1(proof),std::move(error));
      });
      return;
     }
     const bool activity=QJsonDocument::fromJson(source).object()["statement"].toObject()["scope"]==pgn::social::activityProfileScope;
     const auto sign=[inspectWallet,current,owner,root,identity,side,script,source,done,pairedNameWallet,activity](const QString& walletScript){
     pgn::ui::signWalletDisplayLink(inspectWallet,walletScript,identity.genesis,side,script,source,[current,owner,root,identity,side,script,source,done,pairedNameWallet,activity](QString signature,QString error){
      if(!current()){done({},"The wallet connection changed; the name confirmation was discarded.");return;}
      if(error=="PGN_NATIVE_CONSENT_OTHER_WALLET"&&side==pgn::social::NameLinkSide::Native){
       if(const auto wallet=pairedNameWallet()){
        wallet(activity?"signProfileBinding":"signPublicName",{script,"operator",QString::fromUtf8(source)},[current,done](QJsonValue reply,QString failure){
         if(!current()){done({},"The wallet connection changed; the name confirmation was discarded.");return;}
         done(reply.toObject().value("signature").toString(),std::move(failure));
        });return;
       }
      }
      if(!activity&&error=="PGN_NATIVE_CONSENT_OTHER_WALLET"&&(side==pgn::social::NameLinkSide::Native||side==pgn::social::NameLinkSide::Transition)){
       pgn::ui::requestRemoteNameConsent(owner.data(),pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/worker-stream.json",identity,side,script,source,current,done);return;
      }
      done(signature,error=="PGN_NATIVE_CONSENT_OTHER_WALLET"?QString("This wallet does not own the chat identity."):error);
     });
     };
     if(profileSlot.isEmpty()){sign(identity.subject);return;}
     pgn::ui::readWalletSocialContext(inspectWallet,{},[sign,current,done](QJsonObject native,QString error){
      const auto walletScript=native["script"].toString();
      if(!current()||!error.isEmpty()||!pgn::social::displayScript(walletScript)){done({},"The signing wallet changed.");return;}
      sign(walletScript);
     });
    };
   *displayConnection=new pgn::ui::SocialDisplaySession(displayRpc,displaySigner,service->identity(),pgn::app::mutableDataRoot(root)+"/social/"+genesis+"/"+script+"/public-consent.json",socialWeak.data(),service);
   (*displayConnection)->nameStatus=[](QString state,QString detail){pgn::app::recordPublicNameStatus("public_name",state,detail);};
   (*displayConnection)->nameShown=[](QString label){QSettings settings;pgn::ui::observePublicNameOnNetwork(settings,label);};
   // Just before a first name is sent: no ranked miner may already show it (social_name_availability.h).
   (*displayConnection)->guardNames(service->leaderboard);
   (*displayConnection)->nameTaken=[](QString name){
    QSettings settings;pgn::ui::refusePublicNameAsTaken(settings,name);
    pgn::app::recordPublicNameStatus("public_name","name_taken",name);
   };
   {
    const auto identity=service->identity();
    const pgn::app::ProfileActivityBinding::SignNative signNative=[displaySigner,identity](QString actor,QByteArray consent,auto done){
          displaySigner(identity,pgn::social::NameLinkSide::Native,actor,consent,std::move(done));
        };
    // Without a portable profile the wallet's Social key confirms: the miner is then ranked
    // under this profile and its public name (Alex, 10 Dec: "je veux les pseudos").
    auto* binding=!profileSlot.isEmpty()
        ?new pgn::app::ProfileActivityBinding(portableProfile,identity,displayRpc,signNative,service)
        :new pgn::app::ProfileActivityBinding(identity,displayRpc,signNative,
            [displaySigner,identity](QByteArray consent,pgn::app::ProfileActivityBinding::Result done){
              displaySigner(identity,pgn::social::NameLinkSide::Social,identity.subject,consent,std::move(done));
            },service);
    binding->diagnostic=[](QString state,QString detail){pgn::app::recordPublicNameStatus("profile_binding",state,detail);};
    (*displayConnection)->linkActivity=[displayRpc,profileSlot,weak=QPointer<pgn::app::ProfileActivityBinding>(binding)](QString address){
     if(!weak||address.isEmpty()||address==weak->property("pgn_activity_lookup").toString())return;
     // Without a portable profile, the miner is linked only once a public name was agreed:
     // a name declined in the welcome window keeps the chat identity apart from the miner.
     if(profileSlot.isEmpty()){QSettings stored;if(pgn::ui::confirmedSocialProfileName(stored).isEmpty())return;}
     const auto knownAddress=weak->property("pgn_activity_address").toString();
     if(address==knownAddress){weak->ensure(address,weak->property("pgn_activity_script").toString());return;}
     weak->setProperty("pgn_activity_lookup",address);
     displayRpc("validateaddress",{address},[weak,address](QJsonValue value,QString error){
      if(!weak||weak->property("pgn_activity_lookup").toString()!=address)return;
      weak->setProperty("pgn_activity_lookup",QVariant{});
      const auto decoded=value.toObject();
      const auto actor=decoded["scriptPubKey"].toString();
      if(!error.isEmpty()||decoded["isvalid"]!=true||!pgn::social::displayScript(actor))return;
      weak->setProperty("pgn_activity_address",address);
      weak->setProperty("pgn_activity_script",actor);
      weak->ensure(address,actor);
     });
    };
   }
   service->changed=[socialWeak]{if(socialWeak)socialWeak->refresh();};service->diagnostic=[socialWeak](QString error){if(socialWeak)socialWeak->setProperty("pgn_social_service_error",error);};
   socialWeak->setProperty("pgn_social_identity",QJsonObject{{"genesis",genesis},{"script",script}});socialWeak->setIdentity(service->identity());service->start();
  };
  if(!profileSlot.isEmpty())portableProfile->readIdentity(applyIdentity);
  else pgn::ui::readWalletSocialContext(inspectWallet,{},applyIdentity);
 };
 if(useLocalCore){auto* socialBindingTimer=new QTimer(social);socialBindingTimer->setObjectName("pgn-social-binding");socialBindingTimer->setInterval(3000);
  // Until the node answers, the chat says what it is doing: starting, or not running (Alex, 23 Dec 2026).
  const auto tellNode=[socialWeak,inspectWallet,presence=std::make_shared<pgn::ui::NodePresence>()]{if(!socialWeak)return;
   using Node=pgn::ui::SocialView::NodeState;using Is=pgn::ui::NodePresence::Is;
   const auto is=presence->observe(inspectWallet);
   const bool absent=is==Is::Absent;
   socialWeak->setNodeState(absent?Node::Absent:is==Is::Silent?Node::Silent:is==Is::Answering?Node::Unknown:Node::Starting,absent&&inspectWallet?inspectWallet->property("pgn_core_link_detail").toString():QString{});};
  tellNode();
  QObject::connect(socialBindingTimer,&QTimer::timeout,social,[syncSocial,tellNode]{(*syncSocial)();tellNode();});socialBindingTimer->start();}
 else if(goldOnlyTestnet)pgn::app::bindLightSocial(social,lightStatus,protectedWallet,root,lightState,
     pgn::app::mutableDataRoot(root),installedGenesis,socialConnection,lightDisplay,portableProfile);
 // Only the legacy worker below uses these files. A cached address would stop the Gold wallet retry.
 if(testnetMode&&!goldOnlyTestnet){
  QFile identityFile(pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/mining-address.json");
  if(identityFile.open(QIODevice::ReadOnly)&&identityFile.size()<=8192)attachAuditIdentity(QJsonDocument::fromJson(identityFile.readAll()).object());
  // Legacy remote profiles already contain the selected mining identity.
  if(toolsButton->property("pgn_public_audit_address").toString().isEmpty()){
   QFile profile(pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/worker-stream.json");
   const auto genesis=installedGenesis;
   if(profile.open(QIODevice::ReadOnly)&&profile.size()<=65536){
    const auto address=pgn::social::configuredMiningAddress(QJsonDocument::fromJson(profile.readAll()).object(),genesis);
    if(!address.isEmpty())attachAuditIdentity(QJsonObject{{"address",address},{"genesis",genesis}});
   }
  }
 }
 // Full Node mining also signs with the protected key: show that identity, not the Core wallet's address.
 // 10 Dec (Robert, Beta 86: "Waiting for the mining address"): asked once at start, the question was lost when the
 // wallet was busy reading its summary, or when the key did not exist yet (first run). Ask again until it is shown.
 if(goldOnlyTestnet&&protectedWallet){
  auto* identityRetry=new QTimer(&window);identityRetry->setInterval(10000);
  auto asked=std::make_shared<int>(0);
  const auto askIdentity=[toolsButton,protectedWallet,presentWalletIdentity,hasProtectedWallet,identityRetry,asked]{
   if(!toolsButton->property("pgn_public_audit_address").toString().isEmpty()){identityRetry->stop();return;}
   if(!hasProtectedWallet())return;
   // After six questions without an answer, ask once a minute: each question briefly holds the wallet (a payment waits).
   if(++*asked==6)identityRetry->setInterval(60000);
   protectedWallet("miningIdentity",{},presentWalletIdentity);
  };
  QObject::connect(identityRetry,&QTimer::timeout,&window,askIdentity);
  if(protectedAtStartup)askIdentity();
  identityRetry->start();
 }
 pgn::ui::HorizonTray* horizonTray=nullptr;
 if(testnetMode){
  const auto exporter=QCoreApplication::applicationDirPath()+"/EngineRuntime/network/horizon-engine-host"
#ifdef _WIN32
   ".exe"
#endif
   ;
  const auto diagnosticSample=[canvas,inspectWallet,networkSummary,networkObservation,&window]{
   const auto select=[](const QJsonObject& source,std::initializer_list<const char*> keys){QJsonObject value;for(const auto* key:keys)if(source.contains(key))value.insert(key,source.value(key));return value;};
   QJsonObject network{{"status",networkSummary->text()},{"core_state",inspectWallet->property("pgn_core_link_state").toString()}};
   if(*networkObservation){
    const auto& observation=**networkObservation;
    network.insert("height",observation.height);network.insert("genesis",observation.genesis);
    network.insert("tip_hash",observation.tipHash);network.insert("peers",observation.peers?QJsonValue(*observation.peers):QJsonValue{});
    network.insert("synchronizing",observation.synchronizing?QJsonValue(*observation.synchronizing):QJsonValue{});
    network.insert("verified_utc",observation.observedUtc.toString(Qt::ISODateWithMs));
    if(observation.headerHeight)network.insert("headers",*observation.headerHeight);
    const auto link=pgn::wallet::coreLinkState(inspectWallet->property("pgn_core_link_state").toString());
    if(pgn::wallet::verifiedCoreOnline(link,*networkObservation,QDateTime::currentDateTimeUtc())&&
       !observation.nativePeerDiagnostic.isEmpty())
     network.insert("native_peer",observation.nativePeerDiagnostic);
    if(observation.coreInitialBlockDownload)network.insert("initial_block_download",*observation.coreInitialBlockDownload);
    if(observation.tipTime)network.insert("tip_unix_time",*observation.tipTime);
   }
   QJsonArray cpus;const auto controllers=canvas->property("pgn_cpu_controller_states").toJsonObject();
   for(auto it=controllers.begin();it!=controllers.end();++it){if(cpus.size()>=8)break;cpus.append(select(it.value().toObject(),{"state","host","device_id","enabled","controller_connected","requested_threads","threads_active","active_workers","resident_workers","machine_load_percent","positions_per_second","rate_positions_per_second","completed_positions","total_positions","inflight_pieces","buffered_closed_pieces","wall_active_seconds","error","cpu_telemetry","memory_pages"}));}
   const auto* components=window.findChild<QWidget*>("pgn-component-status-strip");
   const auto software=pgn::ui::diagnosticComponentSnapshot(components?components->property("pgn_component_local_snapshot").toJsonObject():QJsonObject{});
   return QJsonObject{{"events_recorded",pgn::diagnostics::recordedEvents()},{"network",network},{"software",software},{"hardware",canvas->property("pgn_diagnostic_hardware").toJsonObject()},{"cpu",cpus},{"mining_control",pgn::ui::diagnosticMiningStartup(canvas)},
    {"ticket",select(canvas->property("pgn_network_ticket_frame").toJsonObject(),{"ticket_number","ticket_id","work_role","phase","bits","start","end","positions","positions_total","current","minimum_gap","speed_rate","average_rate","compute_tests_rate","source_age_ns","network_notice"})}};
  };
  auto* diagnostics=pgn::ui::createDiagnosticCaptureView(exporter,diagnosticSample);
  // Diagnostic study of 9 Dec 2026, step 3: the checks first ("Health"); the recording, export, storage and
  // reset stay whole in "Advanced tools".
  auto* diagnosticsPage=new QWidget;diagnosticsPage->setObjectName("pgn-diagnostics-page");
  auto* diagnosticsSections=new QTabWidget(diagnosticsPage);diagnosticsSections->setObjectName("pgn-diagnostics-sections");diagnosticsSections->tabBar()->setStyleSheet(pgn::ui::WalletTabStyle());  // the sub-tabs of the Wallet
  auto* doctor=pgn::ui::createDiagnosticDoctorView();auto* timelinePage=pgn::ui::createDiagnosticTimelineView();diagnosticsSections->addTab(doctor,"Health");diagnosticsSections->addTab(timelinePage,"Timeline");diagnosticsSections->addTab(diagnostics,"Advanced tools");
  {auto* box=new QVBoxLayout(diagnosticsPage);box->setContentsMargins(0,0,0,0);box->addWidget(diagnosticsSections);}
  // Step 6: only safe actions, each an existing path of Horizon; a button shows only on a measured problem.
  {QMap<QString,std::function<void()>> doctorActions{
    {"open_wallet",[major,walletButton,toolsButton]{major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();}},
    {"analyze_storage",[diagnosticsSections,diagnostics]{diagnosticsSections->setCurrentWidget(diagnostics);if(auto* inspect=diagnostics->findChild<QPushButton*>("pgn-diagnostics-storage-inspect");inspect&&inspect->isEnabled())inspect->click();}},
    {"open_danger_zone",[diagnosticsSections,diagnostics]{diagnosticsSections->setCurrentWidget(diagnostics);if(auto* reset=diagnostics->findChild<QWidget*>("pgn-diagnostics-reset-horizon"))reset->setFocus();}}};
#ifdef Q_OS_WIN
   doctorActions.insert("open_date_time",[]{QDesktopServices::openUrl(QUrl("ms-settings:dateandtime"));});
   if(useLocalCore)doctorActions.insert("allow_peer_port",[]{pgn::app::requestPeerPortFirewallRule(31569);});
#endif
   pgn::ui::setDiagnosticDoctorActions(doctor,doctorActions);}
  {pgn::app::HorizonDiagnosticsSources sources{&window,canvas,inspectWallet,diagnostics,diagnosticSample,root,lightState,installedGenesis,useLocalCore,lightEnvironment};sources.doctor=doctor;sources.timeline=timelinePage;flightRecorder.attach(std::move(sources));}
  // Beside the clock (Alex, 21 Dec 2026, task 30): the icon keeps a live card and a menu.
  // Shown on the Windows title bar, left of Minimise; in the top bar wherever that is not possible (Alex, 21 Dec 2026).
   horizonTray=new pgn::ui::HorizonTray(&window,diagnosticSample,&window);
   window.attachTrayButton(horizonTray->hideButton(),topBox);
  pgn::ui::setDiagnosticContextProvider(diagnostics,[&startupHistory,&window,inspectWallet,updateState,updateSelection,lightState,goldOnlyTestnet,root]{
   const auto linkHistory=[inspectWallet](const char* property){
    static const QRegularExpression networkError(R"(Core RPC read failed \(([0-9]{1,3})\))");
    QJsonArray trace;
    for(const auto& entry:inspectWallet->property(property).toJsonArray()){
     const auto event=entry.toObject();const auto detail=event.value("detail").toString();
     QJsonObject safe{{"state",event.value("state")},{"observed_utc",event.value("observed_utc")}};
     if(event.value("state")=="stopped"&&detail==pgn::wallet::coreDataDirectoryRefusedDetail)
      safe.insert("startup_failure","data_directory_unavailable");
     const auto code=networkError.match(detail);if(code.hasMatch())safe.insert("rpc_transport_code",code.captured(1).toInt());
     if(detail.startsWith("getblockchaininfo:"))safe.insert("rpc_method","getblockchaininfo");
     else if(detail.startsWith("getblockhash(0):"))safe.insert("rpc_method","getblockhash");
     trace.append(safe);
    }
    return trace;
   };
   const auto selectorStatus=updateSelection.preferRunning?QString("portable_preferred"):
      updateSelection.error.isEmpty()?QString("ordinary"):
      updateSelection.error.contains("outside its installation store")?QString("outside_installation_store"):QString("saved_selection_unusable");
   // Paths are only sent to the bundled exporter for bounded local checks.
   // The exporter includes the program folder name, anonymized location IDs
   // and exact mining program path lengths, never the full local paths.
   const QJsonObject locations{{"program",QCoreApplication::applicationDirPath()},
      {"engine_installation",pgn::app::cleanApplicationRoot(root)},
      {"installation",updateState.isEmpty()?QString{}:updateState+"/installation"},
      {"core_runtime",window.property("pgn_update_core_runtime_directory").toString()},
      {"application_data",window.property("pgn_update_data_root").toString()}};
   QJsonObject context{{"startup",startupHistory},{"core_first",linkHistory("pgn_core_first_transitions")},
     {"core_link_history",linkHistory("pgn_core_link_transitions")},{"selector_outcome",selectorStatus},
     {"update_history",pgn::update::componentUpdateDiagnosticHistory(window.property("pgn_update_genesis").toString())},
     {"core_rpc_history",pgn::ui::walletCoreRpcDiagnosticHistory(inspectWallet)},
     {"observed_core_pid",inspectWallet->property("pgn_wallet_embedded_pid").toLongLong()},{"local_paths",locations}};
   if(goldOnlyTestnet){
    const auto failure=pgn::app::readLightWorkerFailure(lightState);
    if(!failure.isEmpty())context.insert("last_light_worker_failure",failure);
   }
   return context;
  });
  pgn::ui::setDiagnosticStorageRoots(diagnostics,[inspectWallet]{
   return pgn::ui::walletStorageDirectories(inspectWallet);
  },[root,installedGenesis,updateState](pgn::ui::DiagnosticStorageRoots& locations,QStringList& notes){
   const auto application=QCoreApplication::applicationDirPath();
   locations.insert("Horizon installation",application);
   locations.insert("Horizon data",pgn::app::mutableDataRoot(root));
   locations.insert("Engine programs",QDir(application).filePath("EngineRuntime"));
   locations.insert("Mining results and checkpoints",pgn::wallet::normalEngineStateDirectory(root,installedGenesis));
   const QDir settings(QDir(pgn::app::mutableDataRoot(root)).filePath("testnet/ui-runtime"));
   const auto readSettings=[&settings](const QString& name){
    QFile file(settings.filePath(name));
    if(!file.open(QIODevice::ReadOnly)||file.size()>65536)return QJsonObject{};
    return QJsonDocument::fromJson(file.readAll()).object();
   };
   const auto includeWorkspace=[&locations](const QString& label,const QJsonArray& arguments,const QString& flag){
    for(qsizetype i=0;i+1<arguments.size();++i)if(arguments.at(i).toString()==flag){
     const auto path=arguments.at(i+1).toString();
     if(QFileInfo(path).isAbsolute())locations.insert(label,path);
     return;
    }
   };
   const auto gpu=readSettings("worker-stream.json");
   includeWorkspace("Configured mining workspace",gpu.value("network_arguments").toArray(),"--state-root");
   if(locations.value("Core data").isEmpty()){
    QFile receipt(QDir(locations.value("Wallet runtime")).filePath("wallet-core.json"));
    if(receipt.open(QIODevice::ReadOnly)&&receipt.size()<=32768){
     const auto profile=QJsonDocument::fromJson(receipt.readAll()).object();
     const auto data=profile.value("data_directory").toString();
     const auto chain=profile.value("chain").toString();
     if(profile.value("product")=="PGN Core"&&QFileInfo(data).isAbsolute()&&(chain=="test"||chain=="main")){
      const QDir network(chain=="test"?QDir(data).filePath("testnet"):data);
      locations.insert("Core data",data);
      const auto walletFolder=profile.value("wallet_directory").toString();
      locations.insert("Wallets",QFileInfo(walletFolder).isAbsolute()?QDir::cleanPath(walletFolder):network.filePath("wallets"));
      locations.insert("Blockchain",network.filePath("blocks"));
      locations.insert("Chain state",network.filePath("chainstate"));
      locations.insert("Ticket and audit history",network.filePath("chainstate-pgn-request-history"));
     }
    }
   }
   pgn::ui::resolveDiagnosticCoreStorage(locations,notes);
   const auto endpoints=readSettings("cpu-controllers.json").value("endpoints").toArray();
   for(qsizetype i=0;i<qMin(qsizetype{8},endpoints.size());++i){
    const auto cpu=endpoints.at(i).toObject();
    const auto program=QFileInfo(cpu.value("program").toString()).baseName();
    if(program.isEmpty()||program.compare("ssh",Qt::CaseInsensitive)==0)continue;
    includeWorkspace(QString("Configured CPU workspace %1").arg(i+1),cpu.value("arguments").toArray(),"--workspace");
   }
   if(!updateState.isEmpty()){
    locations.insert("Update storage",updateState);
    locations.insert("Update cache",QDir(updateState).filePath("cache"));
    locations.insert("Program copies",QDir(updateState).filePath("installation"));
   }
  });
  pgn::ui::setDiagnosticStorageActions(diagnostics,[diagnostics,root,testnetMode](const QString& action,pgn::ui::DiagnosticStorageReply reply){
   struct PreparedStorageAction {
    pgn::update::ComponentUpdateDeployment deployment;
    QJsonObject request;
    QString error;
   };
   auto* preparation=new QFutureWatcher<PreparedStorageAction>(diagnostics);
   QObject::connect(preparation,&QFutureWatcher<PreparedStorageAction>::finished,diagnostics,[diagnostics,preparation,reply]{
    auto prepared=preparation->result();
    preparation->deleteLater();
    if(!prepared.error.isEmpty()){reply({},prepared.error);return;}
    auto* service=new pgn::update::ComponentUpdateService(std::move(prepared.deployment),diagnostics);
    service->onResult=[service,reply](const QJsonObject& value){reply(value,{});service->deleteLater();};
    service->onError=[service,reply](const QString& error){reply({},error);service->deleteLater();};
    if(!service->start(prepared.request)){service->deleteLater();reply({},"Storage maintenance could not start.");}
   });
   preparation->setFuture(QtConcurrent::run([root,testnetMode,action]{
    PreparedStorageAction prepared;
    try{
     const auto context=pgn::ui::walletComponentVersionsContext(root,pgn::wallet::coreRuntimeDirectory(root,testnetMode),testnetMode);
     const auto codeRoot=QFileInfo(context.manifestPath).absolutePath();
     prepared.deployment=pgn::update::componentUpdateDeployment(codeRoot,testnetMode);
     if(!context.genesisHash.isEmpty()&&context.genesisHash!=prepared.deployment.context.value("genesis_hash").toString())
      throw std::runtime_error("Storage maintenance belongs to a different network configuration");
     prepared.request=pgn::update::componentUpdateRequest(prepared.deployment,{},codeRoot,context.mutableDataRoot,action,{"ui"});
    }catch(const std::exception& error){prepared.error=QString::fromUtf8(error.what());}
    return prepared;
   }));
  });
  // "Reset Horizon data". Records the request, then closes and
  // restarts Horizon normally (mining and the node stop first); the reset
  // itself runs at the next start, before anything is launched.
  // Diagnostic study of 9 Dec 2026, step 8 (finding F): the reset no longer sits among the cleanup buttons with the
  // same look; it has its own block under the storage cleanup, with a red border and a plain warning.
  if(auto* storage=diagnostics->findChild<QFrame*>("pgn-diagnostics-storage"))if(auto* outer=qobject_cast<QVBoxLayout*>(diagnostics->layout())){
   auto* frame=new QFrame(diagnostics);frame->setObjectName("pgn-diagnostics-danger");
   frame->setStyleSheet("QFrame#pgn-diagnostics-danger{background:#1f0a10;border:1px solid #ff6474;border-radius:8px;}");
   auto* box=new QVBoxLayout(frame);box->setContentsMargins(14,12,14,12);box->setSpacing(10);
   auto* dangerTitle=new QLabel("Danger zone",frame);dangerTitle->setObjectName("pgn-diagnostics-danger-title");dangerTitle->setStyleSheet("font-size:15px;font-weight:600;color:#ff8a96;");box->addWidget(dangerTitle);
   auto* dangerText=new QLabel("Reset deletes the local chain, the mining engine and the cache data; the wallet folder is never deleted, and the node downloads the chain again afterwards. It asks for a confirmation first.",frame);
   dangerText->setObjectName("pgn-diagnostics-danger-text");dangerText->setWordWrap(true);box->addWidget(dangerText);
   outer->insertWidget(outer->indexOf(storage)+1,frame);
   auto* resetRow=new QHBoxLayout;
   auto* resetButton=new QPushButton("Reset Horizon data",frame);resetButton->setObjectName("pgn-diagnostics-reset-horizon");resetButton->setMinimumHeight(34);
   resetRow->addWidget(resetButton);resetRow->addStretch();
   auto* resetStatus=new QLabel(frame);resetStatus->setObjectName("pgn-diagnostics-reset-status");resetStatus->setTextFormat(Qt::PlainText);resetStatus->setWordWrap(true);
   resetStatus->setText(window.property("pgn_reset_message").toString());resetStatus->setVisible(!resetStatus->text().isEmpty());
   box->addLayout(resetRow);
   box->addWidget(resetStatus);
   QObject::connect(resetButton,&QPushButton::clicked,frame,[&window,&restart,frame,resetStatus,installedGenesis]{
    QDialog confirm(frame);confirm.setWindowTitle("Reset Horizon data");confirm.setObjectName("pgn-reset-horizon-dialog");
    auto* layout=new QVBoxLayout(&confirm);
    auto* text=new QLabel("Horizon will close, then start again and delete its local chain, mining engine and cache data. "
                          "The node downloads the chain again afterwards.\n\nYour wallet folder is never deleted.",&confirm);
    text->setWordWrap(true);layout->addWidget(text);
    auto* corpus=new QCheckBox("Also wipe extra corpus",&confirm);corpus->setObjectName("pgn-reset-horizon-extra-corpus");corpus->setChecked(false);layout->addWidget(corpus);
    auto* buttons=new QDialogButtonBox(&confirm);
    auto* accept=buttons->addButton("Reset and restart Horizon",QDialogButtonBox::DestructiveRole);
    buttons->addButton(QDialogButtonBox::Cancel);buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    QObject::connect(accept,&QPushButton::clicked,&confirm,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&confirm,&QDialog::reject);
    layout->addWidget(buttons);
    if(confirm.exec()!=QDialog::Accepted)return;
    if(!pgn::app::requestHorizonReset(installedGenesis,corpus->isChecked())){
     resetStatus->setText("The reset could not be recorded; nothing was changed.");resetStatus->show();return;
    }
    resetStatus->setText("Reset recorded. Horizon is closing and will start again.");resetStatus->show();
    auto args=QCoreApplication::arguments().mid(1);
    for(const auto& flag:{"--start-hidden","--start-minimized","--update-healthcheck","--resume-mining"})args.removeAll(QString::fromLatin1(flag));
    restart=HorizonRestart{QCoreApplication::applicationFilePath(),std::move(args),QDir::currentPath()};
    QTimer::singleShot(0,&window,[&window]{window.close();});
   });
  }
  tabs->addTab(diagnosticsPage,"Diagnostics");
 }
 // Build the shared navigation after every page is present. The temporary
 // testnet recorder has its own page and remains idle until explicitly started.
 auto* miningNavigation=testnetMode
  ? HorizonCoinNavigation(tabs,{{"01 MINING","LIVE SEARCH"},{"02 NETWORK WORK","TICKETS + AUDITS"},{"03 NUMBER LENS","SCIENCE + EXACT RECORDS"},{"04 BENCHMARK","HARDWARE LAB"},{"05 DIAGNOSTICS","RECORD + EXPORT"}},miningWorkspace)
  : HorizonCoinNavigation(tabs,{{"01 MINING","LIVE SEARCH"},{"02 COMMUNITY","SHARED ORBIT"},{"03 NUMBER LENS","SCIENCE + EXACT RECORDS"},{"04 BENCHMARK","HARDWARE LAB"}},miningWorkspace);
 miningBox->insertWidget(0,miningNavigation);

 if(networkWork){networkWork->onOpenBlock=[major,walletButton,toolsButton,inspectWallet](const QString& hash){major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();if(auto* pages=inspectWallet->findChild<QTabWidget*>("pgn-wallet-subtabs"))pages->setCurrentIndex(1);pgn::ui::inspectWalletBlock(inspectWallet,hash);};networkWork->onOpenAudits=[networkWork,inspectWallet]{pgn::ui::openWalletAuditExplorer(inspectWallet,networkWork);};}
 if(networkWork&&goldOnlyTestnet&&gatewayStatus)networkWork->onOpenAudits=[networkWork,gatewayStatus,inspectWallet,useLocalCore]{
  if(!gatewayStatus->ready()&&useLocalCore){pgn::ui::openWalletAuditExplorer(inspectWallet,networkWork);return;}
  pgn::ui::openAuditExplorerDialog(networkWork,[gatewayStatus](QWidget* parent){
   return new pgn::ui::AuditExplorerView([gatewayStatus](int offset,auto consume){
    gatewayStatus->readWorkView("audits",offset,100,{},std::move(consume));
   },{},parent);
  });
 };
 auto* account=dynamic_cast<pgn::ui::WalletAccountPanel*>(inspectWallet->findChild<QWidget*>("pgn-wallet-account"));
 if(!account)account=dynamic_cast<pgn::ui::WalletAccountPanel*>(inspectWallet);
 pgn::ui::HomeView::Actions homeActions;
 const auto openNotice=std::make_shared<std::function<void(const pgn::social::news::Link&)>>();
 homeActions.refresh=[homeFeed,roleSelector]{homeFeed->refresh();if(roleSelector&&roleSelector->refreshNetworkIndex)roleSelector->refreshNetworkIndex();};
 homeActions.open=[openNotice,major,tabs,miningPage,networkWork,inspectWallet,account,homeFeed,social=QPointer(social)](const QString& where,const QString& id){
  const auto walletPage=[inspectWallet,major](int page){
   major->setCurrentIndex(1);
   if(auto* pages=inspectWallet->findChild<QTabWidget*>("pgn-wallet-subtabs"))pages->setCurrentIndex(page);
  };
  if(where=="mining"||where=="candidate"){major->setCurrentIndex(0);tabs->setCurrentWidget(miningPage);}
  else if(where=="ticket"){major->setCurrentIndex(0);if(networkWork)tabs->setCurrentWidget(networkWork);}
  else if(where=="miners"){major->setCurrentIndex(2);if(social)social->selectSection(pgn::social::Section::Miners);}
  else if(where=="notice"){
   const pgn::social::news::Link link{id.section(':',0,0),id.section(':',1)};
   if(link.valid()&&*openNotice)(*openNotice)(link);
  }else if(where=="network"){
   walletPage(1);
   if(auto* pages=inspectWallet->findChild<QTabWidget*>("pgn-wallet-network-tabs"))pages->setCurrentIndex(1);
  }else if(where=="block"){
   walletPage(1);
   homeFeed->findBlock(id.toInt(),[inspectWallet](const QString& hash){if(!hash.isEmpty())pgn::ui::inspectWalletBlock(inspectWallet,hash);});
  }else{
   walletPage(0);
   if(inspectWallet->property("pgn_wallet_setup_required").toBool())return;
   if(auto* pages=inspectWallet->findChild<QStackedWidget*>("pgn-wallet-pages"))pages->setCurrentIndex(0);
   if(where=="send"){
    if(auto* send=inspectWallet->findChild<QPushButton*>("pgn-wallet-go-send"))send->click();
   }else if(account&&where=="receive")account->showReceivingSetup();
   else if(account&&where=="payment"&&!id.isEmpty())account->showTransaction(id);
  }
 };
 auto* home=new pgn::ui::HomeView(std::move(homeActions),major);
 const int homeIndex=major->addWidget(home);
 pgn::ui::HomeSummary* traySummary=nullptr;
 if(horizonTray){traySummary=new pgn::ui::HomeSummary;horizonTray->card()->addDashboard(traySummary);}
 const auto homeVisibility=[home=QPointer(home),homeFeed=QPointer(homeFeed),horizonTray=QPointer(horizonTray)]{
  if(homeFeed)homeFeed->show(home&&home->isVisible()&&!home->window()->isMinimized(),horizonTray&&horizonTray->card()->dashboardVisible());
 };
 home->onVisibility=homeVisibility;
 if(horizonTray)horizonTray->card()->onDashboardVisibility=[homeVisibility](bool){homeVisibility();};
 homeFeed->fullNode=useLocalCore;
 // Who this person is on the chain: the script this Horizon mines for and those of the wallet on screen.
 homeFeed->ask=[account,toolsButton,installedGenesis,testnetMode,social=QPointer(social)]{
  pgn::ui::HomeLedger::Ask question;
  QSettings kept;
  if(account){
   question.file=account->earnings()->source?account->earnings()->source().first:QString{};
   question.wallet=account->walletScripts();
   // The node names its files once it answers; until then, those of the last time.
   if(question.file.isEmpty())question.file=kept.value("home/ledger").toString();
   else if(kept.value("home/ledger")!=question.file)kept.setValue("home/ledger",question.file);
   if(!QFileInfo(question.file).fileName().startsWith(installedGenesis.left(16)))question.file.clear();
   if(question.wallet.isEmpty())question.wallet=kept.value("home/wallet_scripts").toStringList();
   else if(kept.value("home/wallet_scripts").toStringList()!=question.wallet)kept.setValue("home/wallet_scripts",question.wallet);
  }
  question.own=question.wallet;
  if(toolsButton->property("pgn_public_mining_genesis").toString()==installedGenesis){
   const auto script=pgn::wallet::addressScript(toolsButton->property("pgn_public_audit_address").toString(),
       testnetMode?pgn::core::PgnTestnetAddressPolicy():pgn::core::BasePgnAddressPolicy());
   if(!script.isEmpty()&&!question.own.contains(script))question.own.prepend(script);
  }
  if(social)question.names=social->property("pgn_miner_names").toHash();
  return question;
 };
 const auto readMining=[homeFeed,canvas,ticketProgressRail,miningResults]{
  const auto cycle=ticketProgressRail->property("pgn_ticket_cycle_fraction");
  homeFeed->mining({canvas->property("pgn_network_ticket_frame").toJsonObject(),canvas->property("pgn_diagnostic_hardware").toJsonObject(),
      miningResults->property("pgn_visible_best").toJsonObject(),canvas->property("pgn_network_desired_on").toBool(),
      cycle.isValid()?cycle:ticketProgressRail->property("pgn_ticket_progress_fraction"),
      ticketProgressRail->property("pgn_ticket_cycle_eta_seconds"),ticketProgressRail->property("pgn_ticket_audit_words").toJsonArray()});
 };
 const auto scheduleHome=[homeFeed]{homeFeed->schedule();};
 homeFeed->watch(canvas,{"pgn_network_ticket_frame","pgn_diagnostic_hardware","pgn_network_desired_on"},scheduleHome);
 homeFeed->watch(miningResults,{"pgn_visible_best"},scheduleHome);
 homeFeed->watch(ticketProgressRail,{"pgn_ticket_cycle_fraction","pgn_ticket_progress_fraction","pgn_ticket_cycle_eta_seconds","pgn_ticket_audit_words"},scheduleHome);
 const auto readChain=[homeFeed]{homeFeed->readLedger();};
 homeFeed->watch(social,{"pgn_miner_names"},readChain);
 homeFeed->watch(toolsButton,{"pgn_public_audit_address"},readChain);
 if(auto* explorer=dynamic_cast<pgn::ui::BlockExplorerView*>(inspectWallet->findChild<QWidget*>("pgn-block-explorer")))
  explorer->onRewardsRead=[before=std::move(explorer->onRewardsRead),readChain]{if(before)before();readChain();};
 if(account){
  account->onAccountReading=[homeFeed,account,readChain,scripts=account->walletScripts()](bool reset)mutable{
   homeFeed->account(*account,reset);
   if(std::exchange(scripts,account->walletScripts())!=account->walletScripts())readChain();
  };
  account->watched=[homeFeed]{return homeFeed->homeVisible();};
  homeFeed->readWallet=[account]{account->refreshWallet();};
  homeFeed->account(*account,true);
 }
 homeFeed->present=[homeFeed,home,horizonTray,traySummary,readMining]{
  readMining();
  const auto now=QDateTime::currentDateTimeUtc();
  if(homeFeed->homeVisible())home->present(homeFeed->packet(now));
  if(traySummary&&horizonTray->card()->dashboardVisible())traySummary->present(homeFeed->summary(now));
 };
 auto* primaryGroup=new QButtonGroup(&window);primaryGroup->setExclusive(true);primaryGroup->addButton(pgn,0);primaryGroup->addButton(walletButton,1);primaryGroup->addButton(socialButton,2);primaryGroup->addButton(homeButton,homeIndex);
 QObject::connect(primaryGroup,&QButtonGroup::idClicked,major,[major,toolsButton](int id){major->setCurrentIndex(id);toolsButton->show();});
 QObject::connect(major,&QStackedWidget::currentChanged,primaryGroup,[primaryGroup](int id){if(auto* button=primaryGroup->button(id))button->setChecked(true);});
 {auto* keys=new pgn::ui::TabKeys(&window);const auto pages=miningNavigation->findChildren<QPushButton*>();
  for(int i=0;i<pages.size();++i)keys->add(pages[i],[pgn,tabs,i]{return pgn->isChecked()&&tabs->currentIndex()==i;},pgn);
   for(QAbstractButton* primary:{static_cast<QAbstractButton*>(walletButton),static_cast<QAbstractButton*>(socialButton),static_cast<QAbstractButton*>(homeButton)})keys->add(primary,[primary]{return primary->isChecked();});}
 pgn::ui::bindWalletStartupAttention(inspectWallet,[major,walletButton,toolsButton](QString){major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();});
  if(auto* band=social?miningPage->findChild<QLabel*>("pgn-mining-own-miners"):nullptr)
   social->setOwnMinersListener([band=QPointer<QLabel>(band)](QVector<pgn::social::Miner> own){
    if(!band)return;band->setText(pgn::ui::ownMinersText(own,QDateTime::currentDateTimeUtc()));band->show();});
  showOwned=[&window,root,testnetMode,major,tabs,pgn,walletButton,socialButton,social,toolsButton,canvas,miningPage,records,community,lens,lensGraph,benchmark,engineConfiguration,networkWork,inspectWallet](const QString& section){
  if(section=="MiningCpuAuditValidation"||section=="MiningCpuAttachValidation")return QJsonObject{{"error","Standalone CPU audit execution is retired; CPU qualification uses the normal-ticket cycle"},{"network_accepted",false}};
   const auto resizeMatch=QRegularExpression("^Mining-([0-9]{3,4})x([0-9]{3,4})$").match(section);
  const auto cpuAction=QRegularExpression("^MiningCpu([0-7])(On|Off|Threads([0-9]{1,2}))$").match(section);
  const bool resizeAction=resizeMatch.hasMatch()&&resizeMatch.captured(1).toInt()>=640&&resizeMatch.captured(2).toInt()>=480;
  const bool statisticsAction=QStringList{"MiningStatisticsTicket","MiningStatisticsSession","MiningStatisticsHistory"}.contains(section);
  const QStringList graphActions{"15MIN","1H","6H","1D","1W","1M","1Y","ALL","TIME","LENGTH","CURRENT","HISTORY","RESET"};
  const bool lensAction=section.startsWith("NumberLens-")&&graphActions.contains(section.mid(11));
   const bool miningGraphAction=section.startsWith("Mining-")&&graphActions.contains(section.mid(7));
   const bool recordsAction=QStringList{"RecordsExpand","RecordsCollapse","RecordsCheck"}.contains(section);
  const QStringList communityActions{"FIRSTOPEN","OUR","RESET","ZONE100","MININGZONE","EXACTINVALID","EXACTVALID"};
  const bool communityAction=section.startsWith("Community-")&&communityActions.contains(section.mid(10));
  const QStringList reservationActions{"Reservations","Reservations-Robert","Reservations-Benxy","Reservations-Wizz"};
   if(!statisticsAction&&!cpuAction.hasMatch()&&!resizeAction&&!lensAction&&!miningGraphAction&&!recordsAction&&!communityAction&&!reservationActions.contains(section)&&!QStringList{"Social","SocialMiners","Mining","MiningMaximize","MiningOn","MiningOff","MiningExpand","MiningCollapse","MiningStatus","MiningTotalExpand","MiningTotalCollapse","MiningGroupGpuOn","MiningGroupGpuOff","MiningGroupCpuOn","MiningGroupCpuOff","Community","TicketFirst","TicketDomain","TicketActive","CommunityStatus","PublicRegister","NumberLens","NumberLensStatus","Benchmark","BenchmarkMeasure","BenchmarkStatus","Wallet","Audits","AuditsRegistry","Difficulty","Diagnostics","DiagnosticsStart","DiagnosticsStop","DiagnosticsExport","DiagnosticsHealth","DiagnosticsRun","DiagnosticsCopy","DiagnosticsTimeline","Vanity","VanityCheck","VanityStatus","VanityGenerateCPU","Network","NetworkInspectFirst","Configuration"}.contains(section))return QJsonObject{{"error","Unknown owned QA section"}};

  if(resizeAction){window.showNormal();window.resize(resizeMatch.captured(1).toInt(),resizeMatch.captured(2).toInt());}

   if(statisticsAction){
   major->setCurrentIndex(0);tabs->setCurrentWidget(miningPage);
   const auto selected=section.mid(QString("MiningStatistics").size()).toLower();
   auto* summary=window.findChild<QWidget*>("pgn-session-statistics");
   auto* button=window.findChild<QPushButton*>("pgn-summary-"+selected);
   auto* results=window.findChild<QWidget*>("pgn-mining-results");
   if(!summary||!button||!results)return QJsonObject{{"error","Statistics controls absent"},{"mining_control_changed",false}};
   button->click();QApplication::processEvents();summary->repaint();
   const auto capture=root+"/evidence/owned-"+section+"-"+QString::number(QCoreApplication::applicationPid())+".png";
   const bool saved=window.grab().save(capture);
   return QJsonObject{{"gui_pid",QCoreApplication::applicationPid()},{"section",section},{"capture",capture},{"saved",saved},{"mining_control_changed",false},{"scope",summary->property("pgn_summary_scope").toString()},{"statistics",QJsonValue::fromVariant(summary->property("pgn_summary_statistics"))},{"regions",QJsonValue::fromVariant(summary->property("pgn_summary_layout_regions"))},{"history_error",results->property("pgn_history_statistics_error").toString()},{"ticket_error",results->property("pgn_ticket_statistics_error").toString()}};
  }
  if(section=="PublicRegister"){
   major->setCurrentIndex(0);tabs->setCurrentWidget(community);
   auto* open=community->findChild<QPushButton*>("pgn-public-register-open");if(!open)return QJsonObject{{"error","Public register button unavailable"}};open->click();
   auto* dialog=community->findChild<QWidget*>("pgn-public-register-dialog");if(!dialog)return QJsonObject{{"error","Public register dialog unavailable"}};
   QApplication::processEvents();const auto capture=root+"/evidence/owned-"+section+"-"+QString::number(QCoreApplication::applicationPid())+".png";
   const bool saved=dialog->grab().save(capture);return QJsonObject{{"gui_pid",QCoreApplication::applicationPid()},{"section",section},{"capture",capture},{"saved",saved},{"mining_control_changed",false}};
  }

  if(section.startsWith("Vanity")&&section!="Vanity"){
   auto* view=window.findChild<QWidget*>("pgn-vanity-generator");if(!view)return QJsonObject{{"error","Vanity workspace unavailable"}};
   if(section=="VanityCheck"){auto* button=view->findChild<QPushButton*>("pgn-vanity-check");if(button&&button->isEnabled())button->click();}
   if(section=="VanityGenerateCPU"){
    if(view->property("pgn_vanity_busy").toBool())return QJsonObject{{"error","A real generation is already running"}};
    for(auto* box:view->findChildren<QCheckBox*>())box->setChecked(false);
    const auto boxes=view->findChildren<QCheckBox*>(QRegularExpression("^pgn-vanity-cpu-local-"));if(boxes.isEmpty())return QJsonObject{{"error","Actual local CPU inventory not ready"}};boxes.front()->setChecked(true);
    auto* prefix=view->findChild<QLineEdit*>("pgn-vanity-prefix");prefix->setText("PGNWizz");auto* button=view->findChild<QPushButton*>("pgn-vanity-generate");if(!button||!button->isEnabled())return QJsonObject{{"error","Actual generation unavailable"}};button->click();
   }
   QJsonArray boxes;for(auto* box:view->findChildren<QCheckBox*>())boxes.append(QJsonObject{{"name",box->objectName()},{"label",box->text()},{"checked",box->isChecked()},{"enabled",box->isEnabled()}});
   auto* state=view->findChild<QLabel*>("pgn-vanity-status");auto* address=view->findChild<QLineEdit*>("pgn-vanity-address");return QJsonObject{{"section",section},{"status",state?state->text():QString{}},{"address",address?address->text():QString{}},{"devices",boxes},{"busy",view->property("pgn_vanity_busy").toBool()},{"mining_control_changed",false}};
  }
  if(section=="NetworkInspectFirst"){
   auto* table=window.findChild<QTableWidget*>("pgn-native-network-blocks");if(!table||!table->rowCount())return QJsonObject{{"error","Actual native block table unavailable"}};table->setCurrentCell(0,0);QMetaObject::invokeMethod(table,"cellClicked",Qt::DirectConnection,Q_ARG(int,0),Q_ARG(int,0));return QJsonObject{{"section",section},{"selected_hash",table->item(0,5)->text()},{"mining_control_changed",false}};
  }
  if(reservationActions.contains(section)){
   major->setCurrentIndex(0);tabs->setCurrentWidget(community);
   auto* open=community->findChild<QPushButton*>("pgn-owner-directory-open");if(!open)return QJsonObject{{"error","Reservation directory button unavailable"}};open->click();
   auto* directory=community->findChild<QWidget*>("pgn-owner-directory-dialog");if(!directory)return QJsonObject{{"error","Reservation directory unavailable"}};
   if(auto* search=directory->findChild<QLineEdit*>("pgn-owner-search"))search->setText(section=="Reservations"?QString{}:section.mid(13));
   QApplication::processEvents();
   const auto capture=root+"/evidence/owned-"+section+"-"+QString::number(QCoreApplication::applicationPid())+".png";
   const bool saved=directory->grab().save(capture);
   return QJsonObject{{"gui_pid",QCoreApplication::applicationPid()},{"section",section},{"capture",capture},{"saved",saved},{"mining_control_changed",false}};
  }
  if(section=="CommunityStatus"){
   QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},{"mining_control_changed",false}};
   for(const auto* name:{"pgn-range-calendar-grid","pgn-source-atlas"}){
    auto* view=community->findChild<QWidget*>(QString::fromLatin1(name));if(!view)continue;
    QJsonObject values;
    for(const auto* property:{"pgn_calendar_parent","pgn_calendar_slots","pgn_calendar_first","pgn_calendar_last","pgn_calendar_processed","pgn_calendar_allocated","pgn_first_open_found","pgn_atlas_zoom_blocks","pgn_atlas_zoom_zones","pgn_atlas_current_visible","pgn_atlas_render_ns","pgn_catalog_page_zones"}){
     const auto value=view->property(property);if(value.isValid())values.insert(QString::fromLatin1(property),QJsonValue::fromVariant(value));
    }receipt.insert(QString::fromLatin1(name),values);
   }return receipt;
  }
   if(section=="NumberLensStatus"||section=="MiningStatus"){
    auto* graph=section=="MiningStatus"?canvas:lensGraph;
    auto receipt=pgn::ui::catalogDiagnostics(graph);
   receipt.insert("gui_pid",QCoreApplication::applicationPid());
    for(const auto* name:{"pgn_paint_ns","pgn_plot_cache_hit","pgn_native_visible_points","pgn_native_loading","pgn_native_error","pgn_native_target_revision","pgn_native_display_revision","pgn_native_frame_caption","pgn_catalog_time_points","pgn_catalog_total_points","pgn_graph_history_points","pgn_graph_current_points","pgn_native_history_caption","pgn_graph_x_ticks","pgn_graph_y_ticks","pgn_native_rows_read","pgn_native_render_ns"})receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(graph->property(name)));
   receipt.insert("mining_control_changed",section=="MiningOn"||section=="MiningOff");return receipt;
  }
  if(section=="BenchmarkStatus"){
   const auto* memory=benchmark->findChild<QWidget*>("pgn-benchmark-memory-workspace");
   return QJsonObject{{"gui_pid",QCoreApplication::applicationPid()},{"receipt",benchmark->property("pgn_benchmark_last_receipt").toJsonObject()},{"error",benchmark->property("pgn_benchmark_error").toString()},{"saved_count",benchmark->property("pgn_benchmark_saved_count").toInt()},
    {"memory_executor_available",memory&&memory->property("pgn_benchmark_memory_available").toBool()},
    {"memory_search_running",memory&&memory->property("pgn_benchmark_memory_running").toBool()},
    {"memory_search_receipt",memory?memory->property("pgn_benchmark_memory_receipt").toJsonObject():QJsonObject{}},
    {"memory_search_error",memory?memory->property("pgn_benchmark_memory_error").toString():QString{}},{"mining_control_changed",false}};
  }
  // Showing a page is not showing the window. Hidden replacements must leave
  // the hidden/minimized state before acknowledging the owned show command.
  if(window.isMinimized())window.showNormal();if(section=="MiningMaximize")window.showMaximized();else if(!window.isMaximized())window.showNormal();window.raise();window.activateWindow();
   if(section=="Social"||section=="SocialMiners"){major->setCurrentIndex(2);socialButton->setChecked(true);toolsButton->show();social->selectSection(section=="Social"?pgn::social::Section::Chat:pgn::social::Section::Miners);social->refresh();}
   else if(section=="Audits"||section=="AuditsRegistry"){
    if(networkWork&&networkWork->onOpenAudits){
     major->setCurrentIndex(0);pgn->setChecked(true);tabs->setCurrentWidget(networkWork);
     networkWork->onOpenAudits();
    }else{
     major->setCurrentIndex(1);walletButton->setChecked(true);
     if(auto* pages=inspectWallet->findChild<QTabWidget*>("pgn-wallet-subtabs"))pages->setCurrentIndex(1);
     if(auto* pages=inspectWallet->findChild<QTabWidget*>("pgn-wallet-network-tabs"))pages->setCurrentIndex(3);
    }
    toolsButton->show();
   }
   else if(section=="Wallet"||section=="Difficulty"||section=="Vanity"||section=="Network"){
    major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();
    if(auto* pages=major->widget(1)->findChild<QTabWidget*>("pgn-wallet-subtabs"))
     pages->setCurrentIndex(section=="Vanity"?2:section=="Network"?1:0);
    if(section=="Difficulty")pgn::ui::showWalletNetworkChart(inspectWallet);
   }
   else{major->setCurrentIndex(0);pgn->setChecked(true);toolsButton->show();if(section!="Configuration")engineConfiguration->window()->hide();if(cpuAction.hasMatch()||section.startsWith("MiningTotal")||section.startsWith("MiningGroup")||section=="Mining"||section=="MiningMaximize"||section=="MiningOn"||section=="MiningOff"||section=="MiningExpand"||section=="MiningCollapse"||miningGraphAction||resizeAction||recordsAction)tabs->setCurrentWidget(miningPage);else if(section=="Community"||section=="TicketFirst"||section=="TicketDomain"||section=="TicketActive"||communityAction)tabs->setCurrentWidget(community);else if(section=="NumberLens"||lensAction)tabs->setCurrentWidget(lens);else if(section=="Benchmark"||section=="BenchmarkMeasure")tabs->setCurrentWidget(benchmark);
   else if(section.startsWith("Diagnostics")){auto* capture=window.findChild<QWidget*>("pgn-test-diagnostics");auto* page=window.findChild<QWidget*>("pgn-diagnostics-page");auto* sections=window.findChild<QTabWidget*>("pgn-diagnostics-sections");if(!capture||!page||!sections)return QJsonObject{{"error","Testnet diagnostics are unavailable"}};tabs->setCurrentWidget(page);if(section=="DiagnosticsTimeline")sections->setCurrentWidget(window.findChild<QWidget*>("pgn-timeline"));else if(section=="DiagnosticsHealth"||section=="DiagnosticsRun"||section=="DiagnosticsCopy"){auto* health=window.findChild<QWidget*>("pgn-doctor");sections->setCurrentWidget(health);const auto name=section=="DiagnosticsRun"?"pgn-doctor-run":section=="DiagnosticsCopy"?"pgn-doctor-copy":"";if(*name)if(auto* button=health->findChild<QPushButton*>(name))button->click();}else sections->setCurrentWidget(capture);if(section=="DiagnosticsStart"||section=="DiagnosticsStop"){const auto name=section=="DiagnosticsStart"?"pgn-diagnostics-start":"pgn-diagnostics-stop";if(auto* button=capture->findChild<QPushButton*>(name))button->click();}else if(section=="DiagnosticsExport"){QDir().mkpath(root+"/evidence");pgn::ui::saveDiagnosticCapture(capture,root+"/evidence/diagnostic-"+QString::number(QCoreApplication::applicationPid())+".zip");}}
   else if(auto* dialog=qobject_cast<QDialog*>(engineConfiguration->parentWidget())){dialog->show();dialog->raise();}}
  if(section=="AuditsRegistry"){auto* toggle=window.findChild<QToolButton*>("pgn-audit-registry-toggle");if(!toggle)return QJsonObject{{"error","Audit registry control is unavailable"}};if(!toggle->isChecked())toggle->click();}
  if(section.startsWith("MiningTotal")||section.startsWith("MiningGroup")){QRectF target;bool click=false;if(section.startsWith("MiningTotal")){target=canvas->property("pgn_total_expand_rectangle").toRectF();click=canvas->property("pgn_total_expanded").toBool()!=(section=="MiningTotalExpand");}else{const QString kind=section.contains("Gpu")?"gpu":"cpu";const QByteArray prefix=("pgn_total_"+kind).toLatin1();target=canvas->property((prefix+"_toggle_rect").constData()).toRectF();const auto state=canvas->property((prefix+"_state").constData()).toString();if(state=="unavailable"||state=="pending"||state.isEmpty())return QJsonObject{{"error","Group control is not ready"}};click=state!=(section.endsWith("On")?"on":"off");if(state=="mixed"&&!section.endsWith("On"))return QJsonObject{{"error","A mixed group starts all devices on its first click; request On before Off"}};}if(target.isEmpty())return QJsonObject{{"error","Total card is not rendered"}};if(click){const auto point=target.center();QMouseEvent press(QEvent::MouseButtonPress,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&press);QMouseEvent release(QEvent::MouseButtonRelease,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&release);}}
  if(section=="MiningExpand"||section=="MiningCollapse"){
   const auto device=canvas->property("pgn_managed_source_device").toString();const auto toggle=pgn::ui::miningToggleRect(canvas,device);if(toggle.isEmpty())return QJsonObject{{"error","Managed card is not yet rendered"}};const bool expanded=toggle.width()>100;
   if(expanded!=(section=="MiningExpand")){const auto point=toggle.center()+QPointF(expanded?77.5:51.5,0);QMouseEvent press(QEvent::MouseButtonPress,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&press);QMouseEvent release(QEvent::MouseButtonRelease,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&release);}
  }
  if(cpuAction.hasMatch()){
   const auto ids=canvas->property("pgn_cpu_control_devices").toStringList();const int index=cpuAction.captured(1).toInt();if(index>=ids.size())return QJsonObject{{"error","CPU controller is not ready"}};const auto id=ids[index];pgn::ui::scrollMiningDevicesEnd(canvas);const auto state=canvas->property("pgn_cpu_controller_states").toJsonObject().value(id).toObject();QPointF point;
   if(cpuAction.captured(2).startsWith("Threads")){const auto inventory=canvas->property("pgn_cpu_controller_inventory").toJsonObject().value(id).toObject();const int maximum=inventory.value("maximum_workers").toInt(),workers=cpuAction.captured(3).toInt();if(workers<1||workers>maximum)return QJsonObject{{"error","CPU thread request exceeds inventory"}};const auto slider=pgn::ui::miningBudgetRect(canvas,id);if(slider.isEmpty())return QJsonObject{{"error","CPU budget is not rendered"}};point=QPointF(slider.left()+slider.width()*(maximum>1?qreal(workers-1)/(maximum-1):0.),slider.center().y());
   }else{const bool wanted=cpuAction.captured(2)=="On";if(state.value("enabled").toBool()==wanted)return QJsonObject{{"section",section},{"already_applied",true},{"mining_control_changed",false}};const auto toggle=pgn::ui::miningToggleRect(canvas,id);if(toggle.isEmpty())return QJsonObject{{"error","CPU toggle is not rendered"}};point=toggle.center();}
   QMouseEvent press(QEvent::MouseButtonPress,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&press);QMouseEvent release(QEvent::MouseButtonRelease,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&release);
  }
  if(section=="MiningOn"||section=="MiningOff"){
   const auto device=canvas->property("pgn_managed_source_device").toString();const auto target=pgn::ui::miningToggleRect(canvas,device).center();if(target.isNull())return QJsonObject{{"error","Managed card toggle is unavailable"}};
   QMouseEvent press(QEvent::MouseButtonPress,target,canvas->mapToGlobal(target.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&press);QMouseEvent release(QEvent::MouseButtonRelease,target,canvas->mapToGlobal(target.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QCoreApplication::sendEvent(canvas,&release);
  }
  if(section=="TicketDomain"||section=="TicketActive"){auto* button=community->findChild<QPushButton*>(section=="TicketDomain"?"pgn-atlas-overview":"pgn-atlas-active");if(!button)return QJsonObject{{"error","Ticket atlas control unavailable"}};button->click();}
  if(section=="TicketFirst"){auto* table=community->findChild<QTableWidget*>("pgn-network-ticket-table");if(!table||!table->rowCount())return QJsonObject{{"error","Network tickets not available"}};table->setCurrentCell(0,0);QMetaObject::invokeMethod(table,"cellClicked",Qt::DirectConnection,Q_ARG(int,0),Q_ARG(int,0));}
  if(communityAction){
   const auto action=section.mid(10);
   if(action=="ZONE100"){
    auto* jump=community->findChild<QSpinBox*>("pgn-calendar-jump");
    if(!jump||jump->maximum()<100)return QJsonObject{{"error","Actual zone100 unavailable"}};
    jump->setValue(100);
   }else if(action=="EXACTINVALID"||action=="EXACTVALID"){
    auto* grid=community->findChild<QWidget*>("pgn-range-calendar-grid");
    auto* first=community->findChild<QLineEdit*>("pgn_booking_start");
    auto* last=community->findChild<QLineEdit*>("pgn_booking_end");
    auto* open=community->findChild<QPushButton*>("pgn-booking-exact-toggle");
    auto* apply=community->findChild<QPushButton*>("pgn-booking-exact-apply");
    if(!grid||!first||!last||!open||!apply)return QJsonObject{{"error","Exact selection controls unavailable"}};
    const auto cells=pgn::ui::rangeCalendarSlots(grid->property("pgn_calendar_first").toString(),grid->property("pgn_calendar_last").toString());
    if(cells.size()<2)return QJsonObject{{"error","Exact selection fixture unavailable"}};
    open->click();first->setText(action=="EXACTVALID"?cells[0].start:"not-an-integer");last->setText(cells[1].end);apply->click();
   }else{
    const auto name=action=="FIRSTOPEN"?"pgn-calendar-first-open":action=="OUR"?"pgn-source-atlas-focus":action=="RESET"?"pgn-source-atlas-reset":"pgn-calendar-active";
    auto* button=community->findChild<QPushButton*>(QString::fromLatin1(name));
    if(!button||!button->isEnabled())return QJsonObject{{"error","Actual community navigation unavailable"}};
    button->click();
   }
  }
  if(section=="BenchmarkMeasure"){auto* measure=benchmark->findChild<QPushButton*>("pgn-benchmark-measure");if(!measure||!measure->isEnabled())return QJsonObject{{"error","Actual source measurement unavailable or already running"},{"mining_control_changed",false}};measure->click();}
   if(recordsAction){
    if(section=="RecordsCheck"){if(auto* button=records->findChild<QPushButton*>("pgn-check-record-submissions"))button->click();}
    else if(auto* button=records->findChild<QToolButton*>("pgn-expand-record-submissions"))button->setChecked(section=="RecordsExpand");
   }
   if(lensAction||miningGraphAction){
    auto* graphWidget=miningGraphAction?canvas:lensGraph;
    QApplication::processEvents();
    const QRectF plot=graphWidget->property("pgn_graph_plot_rectangle").toRect();
   if(plot.isEmpty())return QJsonObject{{"error","Scientific graph not painted yet"}};
    const auto action=section.mid(miningGraphAction?7:11);QRectF hit;
   const auto preset=graphActions.indexOf(action);
   if(preset<8)hit=HorizonGraphControls::timeRangeButton(plot,preset);
   else if(action=="TIME"||action=="LENGTH")hit=HorizonGraphControls::axis(plot,action=="TIME"?0:1);
   else if(action=="CURRENT")hit=HorizonGraphControls::current(plot);
   else if(action=="HISTORY")hit=HorizonGraphControls::history(plot);
   else hit=HorizonGraphControls::reset(plot);
    QMouseEvent click(QEvent::MouseButtonPress,hit.center(),graphWidget->mapToGlobal(hit.center().toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(graphWidget,&click);
  }
  const auto path=root+"/evidence/owned-"+section+"-"+QString::number(QCoreApplication::applicationPid())+".png";
  QTimer::singleShot(500,&window,[&window,engineConfiguration,community,section,path]{
   if(section=="Configuration")engineConfiguration->window()->grab().save(path);
   else if(section=="Community-EXACTINVALID"){if(auto* dialog=community->findChild<QWidget*>("pgn-booking-exact-dialog"))dialog->grab().save(path);}
   else window.grab().save(path);
  });
  QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},{"section",section},{"capture",path},{"mining_control_changed",false},
   {"window_visible",window.isVisible()},{"window_minimized",window.isMinimized()}};
  if(section=="Social"||section=="SocialMiners"){
   const auto* editor=social->findChild<QPlainTextEdit*>("pgn-social-draft-body-0");const auto* send=social->findChild<QPushButton*>("pgn-social-send-0");
   receipt.insert("identity",social->property("pgn_social_identity").toJsonObject());receipt.insert("editor_enabled",editor&&editor->isEnabled());receipt.insert("send_enabled",send&&send->isEnabled());receipt.insert("service_error",social->property("pgn_social_service_error").toString());
  }
  if(section=="Community-EXACTINVALID"||section=="Community-EXACTVALID"){
   const auto* dialog=community->findChild<QWidget*>("pgn-booking-exact-dialog");receipt.insert("dialog_visible",dialog&&dialog->isVisible());
   const auto selected=pgn::ui::rangeCalendarSelection(community->findChild<QWidget*>("pgn-range-calendar-grid"));
   if(selected){receipt.insert("selected_start",selected->start);receipt.insert("selected_end",selected->end);}
  }
  return receipt;
 };
 box->addWidget(top);
 if(roleNotice)box->addWidget(roleNotice);
 if(!updateSelection.error.isEmpty()){
  auto* notice=new QLabel("Using this package because the saved update could not be opened.",shell);
  notice->setObjectName("pgn-update-startup-notice");
  notice->setTextFormat(Qt::PlainText);
  notice->setWordWrap(true);
  notice->setToolTip(updateSelection.error);
  notice->setStyleSheet("QLabel{background:#1c211d;color:#e6bd64;padding:6px 14px;border-bottom:1px solid #514631;}");
  box->addWidget(notice);
 }
 box->addWidget(major,1);
 auto* status=new QLabel("Connecting to the mining controller");inspectRuntimeStatus=status;status->setStyleSheet("font-size:12px;color:#9ab6c1;");
 status->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
 auto* hardwareNotice=new QLabel("GPU OBSERVATION PENDING");hardwareNotice->setObjectName("pgn-native-hardware-notice");
 hardwareNotice->setStyleSheet("font-size:11px;color:#9ab6c1;");
 auto* footer=new QWidget;footer->setObjectName("pgn-application-status-footer");footer->setStyleSheet("#pgn-application-status-footer{background:#071820;border-top:1px solid #23424c;}");
 auto* footerBox=new QVBoxLayout(footer);footerBox->setContentsMargins(12,5,12,5);footerBox->setSpacing(3);
 auto* connectionRow=new QHBoxLayout;connectionRow->setSpacing(12);networkSummary->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);connectionRow->addWidget(networkSummary,1);
 new pgn::ui::ChainCatchUpLine(footer,networkSummary);
 auto* componentStatus=new pgn::ui::ComponentStatusStrip(pgn::ui::walletComponentVersionsContext(root,pgn::wallet::coreRuntimeDirectory(root,testnetMode),testnetMode),footer);connectionRow->addWidget(componentStatus);footerBox->addLayout(connectionRow);
 pgn::ui::bindWalletUpdates(inspectWallet,[guard=QPointer(componentStatus)]{if(guard)guard->openComponents();});
 const auto openNewsLink=[major,tabs,miningPage,pgn,inspectWallet,walletButton,social,socialButton,toolsButton,componentStatus,
                          useLocalCore,networkWork,lightStatus,owner=QPointer<QWidget>(&window)](const pgn::social::news::Link& link){
    if(!link.valid()||link.kind.isEmpty())return;
    if(link.kind=="page"&&link.value=="Updates"){componentStatus->openComponents();return;}
    if(link.kind=="page"&&link.value=="Mining"){
        major->setCurrentIndex(0);pgn->setChecked(true);tabs->setCurrentWidget(miningPage);toolsButton->show();return;
    }
    if(link.kind=="page"&&(link.value=="Chat"||link.value=="Leaderboard")){
        major->setCurrentIndex(2);socialButton->setChecked(true);toolsButton->show();
        social->selectSection(link.value=="Chat"?pgn::social::Section::Chat:pgn::social::Section::Miners);return;
    }
    if(!useLocalCore&&link.kind=="ticket"&&networkWork){
        major->setCurrentIndex(0);pgn->setChecked(true);tabs->setCurrentWidget(networkWork);toolsButton->show();
        networkWork->showTicketNumber(link.value);return;
    }
    if(!useLocalCore&&link.kind=="block"&&lightStatus){
        lightStatus->readSocial("getblockhash",{link.value.toInt()},[owner,title=link.label()](QJsonValue reply,QString error){
            if(!owner)return;
            auto* box=new QMessageBox(QMessageBox::Information,title,error.isEmpty()?"Block hash\n"+reply.toString():error,QMessageBox::Ok,owner);
            box->setAttribute(Qt::WA_DeleteOnClose);box->setTextFormat(Qt::PlainText);box->setTextInteractionFlags(Qt::TextSelectableByMouse);box->open();
        });
        return;
    }
    major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();
    if(auto* pages=inspectWallet->findChild<QTabWidget*>("pgn-wallet-subtabs"))pages->setCurrentIndex(link.kind=="page"?0:1);
    if(link.kind!="page")pgn::ui::inspectWalletReference(inspectWallet,link.kind=="ticket"?"#"+link.value:link.value);
 };
 social->setNewsPage(pgn::ui::webPage("news.html"));
 social->setNewsLinkOpener(openNewsLink);
 *openNotice=openNewsLink;
 // Connection internals remain available to diagnostic inspection; the public
 // footer has a single stable row for network and component status.
 status->setParent(footer);status->hide();hardwareNotice->setParent(footer);hardwareNotice->hide();box->addWidget(footer);window.setCentralWidget(shell);
 // A reversible graph-only safety switch. Source journals and control paths
 // belong to the engine/bridge, never to the expensive visualization consumer.
 QFile graphPolicy(pgn::app::mutableDataRoot(root)+"/runtime/graph-policy.json");
 const bool graphsPaused=!testnetMode&&graphPolicy.open(QIODevice::ReadOnly) &&
     QJsonDocument::fromJson(graphPolicy.readAll()).object().value("inputs_paused").toBool();
 canvas->setProperty("pgn_graph_inputs_paused",graphsPaused);
 if(graphsPaused){auto* notice=new QLabel("GRAPH INPUT PAUSED · exact results still archived · mining and controls remain live");
  notice->setStyleSheet("font:8px monospace;color:#ffad4a;padding:3px 12px;");box->insertWidget(box->count()-1,notice);}
 pgn->present(pgn::ui::miningCardStates(canvas));
 pgn::mining::NativeBridge bridge;
#ifdef _WIN32
 std::unique_ptr<pgn::mining::NativeApplicationRuntime> nativeRuntime;
 std::unique_ptr<pgn::mining::NativeHardwareMonitor> hardwareMonitor;
#endif
 std::unique_ptr<pgn::mining::ApplicationMiningClose> applicationClose;
 std::unique_ptr<pgn::mining::ApplicationMiningStart> applicationStart;
 std::unique_ptr<pgn::verification::SourceProofRuntime> proofRuntime;
 const auto proofDisplayRun=std::make_shared<QString>();
 bookings->onDispatch=[&bridge](const QString& id){bridge.dispatch(id);};
 bridge.onDispatch=[bookings,status](const QString&,bool accepted,const QString& detail){bookings->reloadDispatchState();status->setText((accepted?"NEXT LOCAL RANGE SCHEDULED · ":"NEXT RANGE NOT CONFIRMED · ")+detail);};
  bridge.onDevice=[canvas,lensGraph,miningResults,bookings,pgn,benchmark,engineConfiguration](const auto& sample){pgn::ui::presentDevice(canvas,sample);pgn::ui::presentDevice(lensGraph,sample);pgn::ui::presentMiningResultsSource(miningResults,sample);pgn::ui::presentEngineTools(benchmark,sample);pgn::ui::presentEngineTools(engineConfiguration,sample);pgn->present(pgn::ui::miningCardStates(canvas));
  bookings->observeRuntime(sample.runId,sample.domainStart,sample.domainEnd,sample.gpuUuid,sample.gpuName,
      sample.rowsCompleted,sample.observedUtc,sample.raw.value("pgn_process_running").toBool());};
 bridge.onResources=[canvas,pgn,benchmark,bookings](const auto& sample){
  canvas->setProperty("pgn_hardware_observed_utc",sample.observedUtc.toUTC().toString(Qt::ISODateWithMs));
  canvas->setProperty("pgn_hardware_devices",sample.devices.size());
  canvas->setProperty("pgn_hardware_stale",sample.stale);
  if(sample.valid&&!sample.stale){
   const auto managed=canvas->property("pgn_managed_source_device").toString();
   for(const auto& device:sample.devices)if(device.kind=="GPU"&&device.deviceId.compare(managed,Qt::CaseInsensitive)==0)
    bookings->observeDeviceIdentity(device.deviceId,device.name,sample.observedUtc);
  }
  pgn::ui::presentResources(canvas,sample);pgn::ui::presentBenchmarkResources(benchmark,sample);pgn->present(pgn::ui::miningCardStates(canvas));};
 bridge.onTestDevice=[canvas,pgn](const auto& sample){pgn::ui::presentTestDevice(canvas,sample);pgn->present(pgn::ui::miningCardStates(canvas));};
 bridge.onGap=[canvas](const auto& event){pgn::ui::presentGap(canvas,event);};
 bridge.onControl=[canvas,pgn](const auto& device,const auto& id,bool applied,const auto& detail){pgn::ui::resolveDeviceControl(canvas,device,id,applied,detail);pgn->present(pgn::ui::miningCardStates(canvas));};
 bridge.onStatus=[status](const auto& text){status->setText(text);};
  bridge.onNativeIndex=[canvas,lensGraph,miningResults,&proofRuntime,proofDisplayRun](const auto& data){
  pgn::ui::presentNativeIndex(canvas,data);pgn::ui::presentNativeIndex(lensGraph,data);
   pgn::ui::presentMiningResultsIndex(miningResults,data);
  const auto run=data.value("current").toObject().value("scope").toString();
  static const QRegularExpression sourceRun("^[0-9a-f]{32}$");
  if(data.value("complete").toBool()&&!data.value("archive_only").toBool()&&sourceRun.match(run).hasMatch()&&run!=*proofDisplayRun){
   *proofDisplayRun=run;pgn::ui::presentLocalSourceProofStatus(canvas,{});
  }
  if(proofRuntime)proofRuntime->observeNativeIndex(data);
 };
 bridge.onSourceCompletion=[bookings](const auto& receipt,bool reload){bookings->observeSourceCompletion(receipt,reload);};
 bridge.onModuleRegistry=[engineConfiguration](const QJsonObject& packet){pgn::ui::presentEngineModuleRegistry(engineConfiguration,packet);};
 bridge.onModuleCapabilities=[engineConfiguration](const auto& declaration,const auto& observed,const auto& artifact){
  pgn::ui::presentEngineModuleCapabilities(engineConfiguration,declaration,observed,artifact);
 };
 bridge.onBatchBegin=[canvas]{pgn::ui::beginHistoryBatch(canvas);};
 bridge.onBatchEnd=[canvas]{pgn::ui::endHistoryBatch(canvas);};
 pgn::ui::bindMiningControls(canvas,[&bridge,&applicationStart](const auto& device,const auto& id,bool enabled){
  if(applicationStart)applicationStart->control(device,id,enabled);else bridge.control(device,id,enabled);
 });
 if(legacyResidentViewer&&!testnetMode){
  status->setText("OBSERVATION ONLY · saved history preserved · mining controls not attached");
  pgn::ui::bindMiningControls(canvas,{});
 #ifdef _WIN32
  if(!config.isEmpty()){
   const auto directory=QFileInfo(pgn::app::mutableDataRoot(root)+"/runtime").absoluteFilePath();
   const pgn::mining::NativeRuntimePaths paths{QFileInfo(bookings->historyDatabase()).absoluteFilePath(),directory+"/scientific-history.sqlite",directory+"/source-journals",directory+"/engine-modules.sqlite",QStringLiteral("C:\\PGN\\runtime\\current-job\\checkpoint")};
   const auto systemRoot=qEnvironmentVariable("SystemRoot");
   const auto transport=pgn::mining::loadNativeRuntimeConfiguration(QFileInfo(config).absoluteFilePath(),QDir::fromNativeSeparators(systemRoot)+"/System32/OpenSSH/ssh.exe",paths);
   if(transport.available()){
    hardwareMonitor=std::make_unique<pgn::mining::NativeHardwareMonitor>(transport.configuration->endpoint,&bridge);
     hardwareMonitor->onAvailability=[hardwareNotice,canvas](bool available,const QString& error){
     hardwareNotice->setText(available?"REMOTE GPU CONNECTED · READ ONLY":"REMOTE GPU OBSERVATION UNAVAILABLE");
     hardwareNotice->setToolTip(error);
      canvas->setProperty("pgn_native_hardware_availability",available);
      canvas->setProperty("pgn_native_hardware_notice",error);
    };
    if(!hardwareMonitor->start())hardwareNotice->setText("REMOTE GPU OBSERVATION NOT ATTACHED");
   }else hardwareNotice->setText("REMOTE GPU CONFIGURATION UNAVAILABLE · "+transport.error.left(120));
  }
 #endif
 }
 else if(!testnetMode&&!config.isEmpty()){
#ifdef _WIN32
  const QString runtimeDirectory=QFileInfo(pgn::app::mutableDataRoot(root)+"/runtime").absoluteFilePath();
  const QString checkpointLabel=QStringLiteral("C:\\PGN\\runtime\\current-job\\checkpoint");
  pgn::mining::NativeRuntimePaths paths{QFileInfo(bookings->historyDatabase()).absoluteFilePath(),
      runtimeDirectory+"/scientific-history.sqlite",runtimeDirectory+"/source-journals",runtimeDirectory+"/engine-modules.sqlite",checkpointLabel};
  const auto systemRoot=qEnvironmentVariable("SystemRoot");
  const auto transport=pgn::mining::loadNativeRuntimeConfiguration(QFileInfo(config).absoluteFilePath(),
      systemRoot.isEmpty()?QString{}:QDir::fromNativeSeparators(systemRoot)+"/System32/OpenSSH/ssh.exe",paths);
  canvas->setProperty("pgn_relay_runtime_source","native-in-process");
  canvas->setProperty("pgn_relay_program",QString{}); // No Node/service fallback.
  canvas->setProperty("pgn_relay_error",transport.error);
  if(transport.available()){
  paths=transport.configuration->paths;
  canvas->setProperty("pgn_source_only_control",transport.configuration->sourceOnly);
  try{
   pgn::mining::NativeApplicationRuntimeConfig runtimeConfig;
   runtimeConfig.transport=*transport.configuration;runtimeConfig.sourceRegistryDirectory=runtimeDirectory;
   runtimeConfig.timingAudit=QCoreApplication::arguments().contains("--native-timing-audit");
   const bool timingAudit=runtimeConfig.timingAudit;
   nativeRuntime=std::make_unique<pgn::mining::NativeApplicationRuntime>(std::move(runtimeConfig),&bridge);
   canvas->setProperty("pgn_managed_source_device",nativeRuntime->managedSourceDevice());
   // Same local resource policy as the qualified finite producer. It does not
   // define any chain rule. Private one-thread actor, not a backend/process.
   proofRuntime=std::make_unique<pgn::verification::SourceProofRuntime>(pgn::app::mutableDataRoot(root)+"/runtime/scientific-history.sqlite",
       pgn::app::mutableDataRoot(root)+"/runtime/native-source-certificates.sqlite",pgn::verification::SourceProofPolicy{4,{{128,32,32},10000},{10002,1048576,32,1}});
   proofRuntime->setEnabled(false);canvas->setProperty("pgn_cpu_audit_enabled",false);
  const QPointer<QWidget> proofCanvas(canvas);
   proofRuntime->onPage=[proofCanvas,proofDisplayRun](const pgn::verification::SourceProofPage& page){
    if(!proofCanvas)return;
    const QJsonObject value{{"scope","LOCAL_CERTIFIED_PAIRS_ONLY"},{"run",page.run},
     {"declared_identity_sha256",page.identitySha256},{"policy_sha256",page.policySha256},
     {"total",QString::number(page.total)},{"verified",QString::number(page.verifiedTotal)},{"rejected",QString::number(page.rejectedTotal)},
     {"after_gap_id",QString::number(page.after)},{"source_watermark",QString::number(page.through)},{"more",page.more},
     {"error",page.cancelled&&page.error.isEmpty()?QStringLiteral("Local proof cancelled without a complete outcome"):page.error},
     {"worker_observed_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"network_credit",false},{"range_coverage",false}};
    pgn::ui::presentLocalSourceProofStatus(proofCanvas,pgn::ui::projectLocalSourceProofStatus(*proofDisplayRun,value,proofCanvas->property("pgn_local_source_proof").value<QJsonObject>()));
   };
   pgn::ui::addProfileTool(toolsButton,"Retry held local proof worker",[&proofRuntime]{if(proofRuntime)proofRuntime->retry();});
   if(auto* cpuAudit=pgn::ui::addProfileToggle(toolsButton,"Independent CPU audit",false))QObject::connect(cpuAudit,&QAbstractButton::toggled,&window,[&proofRuntime,canvas](bool enabled){if(proofRuntime)proofRuntime->setEnabled(enabled);canvas->setProperty("pgn_cpu_audit_enabled",enabled);canvas->update();});
   if(timingAudit){
    struct AuditBudget {qsizetype bytes{};int events{},dropped{};};
    const auto budget=std::make_shared<AuditBudget>();
    nativeRuntime->onTiming=[canvas,budget](const QJsonObject& packet){
     const auto line=QJsonDocument(packet).toJson(QJsonDocument::Compact);
     // Diagnostic metadata only. Neither this byte budget nor a dropped
     // diagnostic event changes RAW admission, source age or close authority.
     if(budget->events>=64||line.size()>2048||budget->bytes+line.size()+1>49152){
      ++budget->dropped;canvas->setProperty("pgn_native_timing_dropped",budget->dropped);return;
     }
     ++budget->events;budget->bytes+=line.size()+1;
     canvas->setProperty("pgn_native_timing_events",budget->events);
     canvas->setProperty("pgn_native_timing_bytes",budget->bytes);
     canvas->setProperty("pgn_native_timing_dropped",budget->dropped);
     std::cout<<line.toStdString()<<std::endl;
    };
   }
   nativeRuntime->onStatus=[status](const QString& text){status->setText(text);};
   nativeRuntime->onPacket=[canvas,hardwareNotice](const QJsonObject& packet){
    const auto type=packet.value("type").toString();
    if(type=="native_hardware_availability"){
     const auto state=packet.value("state").toString();
     const bool heldDriver=canvas->property("pgn_native_driver_hold").toBool();
     if(state=="available")canvas->setProperty("pgn_native_driver_hold",false);
     const auto text=state=="available"?QStringLiteral("GPU DRIVER AVAILABLE"):
         state=="driver_unavailable"||heldDriver?QStringLiteral("GPU DRIVER UNAVAILABLE"):QStringLiteral("GPU OBSERVATION UNKNOWN");
     hardwareNotice->setText(text);hardwareNotice->setToolTip(text+'\n'+packet.value("observed_utc").toString()+'\n'+packet.value("error").toString().left(400));
     hardwareNotice->setStyleSheet(state=="available"?"font:8px monospace;color:#78b9c6;padding:3px 12px;":"font:8px monospace;color:#f6c566;padding:3px 12px;");
     canvas->setProperty("pgn_native_hardware_availability",packet.toVariantMap());canvas->setProperty("pgn_native_hardware_notice",text);
    }
    // Keep the real read-attempt outcome independent of both the shared
    // status label and the optional, bounded timing trace. It is not Ready.
    if(type=="native_source_attempt")canvas->setProperty("pgn_native_source_attempt",packet.toVariantMap());
    if(type=="application_start_inventory"||type=="native_work_boundary_inventory"||type=="application_close_inventory"){
     canvas->setProperty("pgn_native_inventory_type",type);
     canvas->setProperty("pgn_native_inventory_accepted",packet.value("accepted").toBool());
     canvas->setProperty("pgn_native_inventory_error",packet.value("error").toString().left(400));
     // Retain the bounded verifier receipt, including a precise refusal reason.
     // Inventory acquisition alone never establishes conserved resume lineage.
     canvas->setProperty("pgn_native_inventory_lineage",packet.value("snapshot").toObject().value("resume_lineage").toObject().toVariantMap());
     if(packet.value("retry_read_after_driver_recovery")==true){
      // Validated full physical inventory, not a rejected vendor CSV frame.
      // Subsequent UNKNOWN reads do not erase this retained failure reason;
      // only an actual positive vendor observation clears it.
      canvas->setProperty("pgn_native_driver_hold",true);hardwareNotice->setText("GPU DRIVER UNAVAILABLE");
      hardwareNotice->setToolTip(packet.value("error").toString().left(400));
      hardwareNotice->setStyleSheet("font:8px monospace;color:#f6c566;padding:3px 12px;");
      canvas->setProperty("pgn_native_hardware_notice",hardwareNotice->text());
     }
    }
   };
    // The explicit remote runtime determines the checkpoint label; it is never
    // opened locally or inferred from a packet.
   applicationClose=std::make_unique<pgn::mining::ApplicationMiningClose>(&window,&app,&bridge,
        paths.bookingDatabase,paths.checkpointLabel,nullptr,!transport.configuration->sourceOnly);
   applicationClose->onStatus=[status,canvas,&applicationClose](const QString& text){
    status->setText(text);
    canvas->setProperty("pgn_application_close_ready",applicationClose->readyToQuit());
    // SOURCE refreshes may replace the shared status label. Preserve the
    // independent close barrier's reason; a fresh inventory is not CloseReady.
    canvas->setProperty("pgn_application_close_status",text.left(512));
   };
   applicationStart=std::make_unique<pgn::mining::ApplicationMiningStart>(&bridge,
        paths.bookingDatabase,runtimeDirectory,nullptr,paths.checkpointLabel);
   applicationStart->onStatus=[status,bookings,canvas](const QString& text){bookings->reloadDispatchState();status->setText(text);canvas->setProperty("pgn_application_start_status",text.left(512));};
   // Same user-only local endpoint and same admitted application start path as
   // the painted control. No new daemon, SSH shortcut or physical ACK fiction.
   startOwned=[&](const QString& id){
    if(!nativeRuntime||nativeRuntime->stopped()||!applicationStart)return QJsonObject{{"request_delivered",false},{"error","Native application unavailable"}};
    applicationStart->control(nativeRuntime->managedSourceDevice(),id,true);
    const auto message=applicationStart->status();
    return QJsonObject{{"request_id",id},{"request_delivered",true},
        {"status",message},{"scope","DELIVERED_TO_APPLICATION_START_NOT_ADMISSION_OR_PHYSICAL_OWNERSHIP"}};
   };
   stopOwned=[&](const QString& id){
    if(!nativeRuntime||nativeRuntime->stopped()||!applicationStart)return QJsonObject{{"request_delivered",false},{"error","Native application unavailable"}};
    applicationStart->control(nativeRuntime->managedSourceDevice(),id,false);
    return QJsonObject{{"request_id",id},{"request_delivered",true},{"status",applicationStart->status()},
        {"scope","DELIVERED_TO_APPLICATION_STOP_NOT_PHYSICAL_ACK"}};
   };
   const QPointer<pgn::mining::NativeApplicationRuntime> runtimeOwner(nativeRuntime.get());
   const QPointer<pgn::verification::SourceProofRuntime> proofOwner(proofRuntime.get());
   applicationClose->onDrainBeforeQuit=[runtimeOwner,proofOwner,status](auto done){
    if(!runtimeOwner)throw std::runtime_error("Native runtime unavailable during observer cleanup");
    const auto drainNative=[runtimeOwner,status,done=std::move(done)]{
     if(!runtimeOwner){status->setText("Close held: native owner disappeared during proof drain");return;}
     if(runtimeOwner->stopped()){done();return;}
     const auto previous=runtimeOwner->onStopped;
     runtimeOwner->onStopped=[previous,done]{if(previous)previous();done();};runtimeOwner->stop();
    };
    if(!proofOwner||proofOwner->stopped()){drainNative();return;}
    const auto previous=proofOwner->onStopped;
    proofOwner->onStopped=[previous,drainNative]{if(previous)previous();drainNative();};proofOwner->stop();
   };
   maintenanceOwned=[runtimeOwner,&applicationClose]{
    // Distinct developer endpoint: stop ONLY this UI's observers/actuation,
    // never send the normal physical AppClose command. Drain before Quit.
    if(!runtimeOwner||!applicationClose)return QJsonObject{{"accepted",false},{"error","Owned native observer drain unavailable"}};
    const auto normalDrain=applicationClose->onDrainBeforeQuit;
    if(!normalDrain)return QJsonObject{{"accepted",false},{"error","Owned observer drain hook unavailable"}};
    // Freeze ONLY if requestMaintenanceDetach admits this Idle-phase request.
    // A refused maintenance request must not disrupt a normal close in flight.
    applicationClose->onDrainBeforeQuit=[runtimeOwner,normalDrain](auto done){
     if(!runtimeOwner)throw std::runtime_error("Native observer owner disappeared before maintenance freeze");
     runtimeOwner->stop();normalDrain(std::move(done));
    };
    const bool accepted=applicationClose->requestMaintenanceDetach();
    applicationClose->onDrainBeforeQuit=normalDrain;
    return QJsonObject{{"accepted",accepted},{"scope","DEVELOPER_UI_OBSERVER_DETACH_NOT_PHYSICAL_CLOSE_READY"}};
   };
   const bool attached=nativeRuntime->start();canvas->setProperty("pgn_native_runtime_started",attached);
   if(!attached)status->setText("Native runtime attachment refused · no Node/service fallback · no mining started");
  }
  catch(const std::exception& error){status->setText("Native runtime unavailable · "+QString::fromUtf8(error.what()).left(300));}
  }
  else status->setText("Native transport unavailable · "+transport.error.left(300));
#else
  status->setText("Native SOURCE runtime is not qualified on this platform · no Node/service fallback");
#endif
 }
 if(testnetMode){
  ticketProgressRail->onWorkSelected=[canvas,miningResults,records](const QJsonObject& frame){
   canvas->setProperty("pgn_presented_work_frame",frame);
   pgn::ui::presentMiningTicketData(miningResults,frame);pgn::ui::presentRecordTicketData(records,frame);
  };
 }
 if(goldOnlyTestnet){
  const auto& state=lightState;
  const auto& paired=pairedExecutor;
  const auto remoteMining=paired?paired->mining(installedGenesis):std::nullopt;
  auto* lightWorker=new pgn::app::HorizonLightWorker(&window,root,state,installedGenesis,miningToggle,testnetSummary,lightEnvironment,remoteMining);
  lightWorker->onDiagnostic=flightRecorder.minerHook(canvas);
  lightWorker->onGatewayExchange=[roleSelector](const pgn::ui::GatewayExchange& exchange){
   if(roleSelector)roleSelector->recordGatewayExchange(exchange);
  };
  if(useLocalCore&&!paired){
   lightWorker->beforeLaunch=[&window,installedGenesis,directory=ownedGatewayDirectory,issuerFreeChain](QProcessEnvironment& environment){
    // Plan 81: on an issuer-free chain only this node serves its miner. Wait for it, never mine elsewhere.
    if(issuerFreeChain)
     return pgn::app::preferOwnedGoldWork(environment,directory,installedGenesis)?QString{}:QStringLiteral("Preparing this node's gateway");
    if(window.property("pgn_owned_work_supported").toBool())
     (void)pgn::app::preferOwnedGoldWork(environment,directory,installedGenesis);
    return QString{};
   };
  }
  if(peerLightMiner&&!paired){
   lightWorker->preparingCheckMs=500;
   lightWorker->beforeLaunch=[installedGenesis,directory=lightGatewayDirectory](QProcessEnvironment& environment){
    return pgn::app::preferLightGateway(environment,directory,installedGenesis)?QString{}:QStringLiteral("Looking for a full node on the network");
   };
  }
  miningToggle->hide();testnetSummary->hide();
  auto* lightMining=new pgn::ui::HorizonLightMiningPresentation(&window);
  auto device=std::make_shared<FrontierResourceDevice>();
  auto pendingControl=std::make_shared<QString>();
  lightMining->changed=[canvas,ticketProgressRail,status,pgn,lightWorker,lightMining,
                       device,pendingControl,state,installedGenesis,testnetSummary,sequence=qint64{},
                       streamId=QUuid::createUuid().toString(QUuid::WithoutBraces),gapRates=pgn::mining::GapRateWindow{},
                       verifiedRoot=QString{},report=QJsonObject{}]() mutable {
    const auto observed=lightMining->observation();
    canvas->setProperty("pgn_light_worker_frame",observed);
    const auto phase=observed.value("phase").toString();
    const auto message=testnetSummary->text();
    canvas->setProperty("pgn_network_desired_on",lightWorker->requested());
    const bool audit=observed.value("work_role")=="audit";
    const bool retained=phase=="computed"||phase=="staged";
    const bool active=lightMining->active()&&phase=="computing"&&!observed.value("sample_stale").toBool();
    const auto reportRoot=observed.value("report_root").toString();
    if(reportRoot!=verifiedRoot){
     report=pgn::ui::HorizonLightMiningPresentation::retainedReport(state,installedGenesis,observed);
     verifiedRoot=report.isEmpty()?QString{}:reportRoot;
    }
    auto packet=miningViewPacket(observed,report,*lightMining,*lightWorker,device->deviceId,message,streamId,++sequence);
    const auto data=observed.value("result_scope").toObject();
    const auto statistics=data.value("statistics").toObject();
    canvas->setProperty("pgn_network_ticket_frame",packet);
    canvas->setProperty("pgn_worker_stream_phase",packet.value("phase").toString());
    ticketProgressRail->present(packet);
    auto tip=message;
    tip.replace("Light Miner","Miner");
    const auto startup=canvas->property("pgn_local_runtime_status").toString();
    if(!startup.isEmpty())tip+="\n"+startup;
    if(retained&&!reportRoot.isEmpty())tip+="\nReport "+reportRoot;
    ticketProgressRail->setToolTip(tip);
    status->setText(message);
    if(!device->deviceId.isEmpty()&&!observed.isEmpty()){
     FrontierTelemetrySnapshot lane;
     lane.stale=observed.value("sample_stale").toBool();
     lane.authoritative=true;lane.sequence=sequence;lane.observedUtc=QDateTime::currentDateTimeUtc();
     lane.runId=observed.value("ticket_id").toString();lane.sourceMode="live";lane.gpuUuid=device->deviceId;
     lane.gpuName=device->name;
     lane.state=active?"running":retained?"complete":"idle";lane.terminalSealed=retained;
     lane.producerStatus=lane.state;
     lane.domainStart=observed.value("start").toString();lane.domainEnd=observed.value("end").toString();
     lane.rowsCompleted=packet.value("positions").toString();lane.rowsTotal=packet.value("positions_total").toString();
     if(packet.value("bits").isDouble())lane.numberBits=packet.value("bits").toInt();
     if(active&&observed.value("gpu_utilization").isDouble())lane.gpuSmUtilPercent=observed.value("gpu_utilization").toDouble();
     if(active&&observed.value("speed_rate").isDouble())lane.e2ePositionsPerSecond=observed.value("speed_rate").toDouble();
     if(active&&observed.value("average_rate").isDouble())lane.e2eWindowPositionsPerSecond=observed.value("average_rate").toDouble();
     if(active&&observed.value("compute_tests_rate").isDouble())lane.powmPerSecond=observed.value("compute_tests_rate").toDouble();
     lane.raw={{"pgn_work_role",audit?"audit":"search"},{"pgn_device_enabled",lightWorker->reconnecting()||((active||lightWorker->stopping()||lightWorker->draining())&&lightMining->active())},{"pgn_device_draining",lightWorker->draining()},{"pgn_device_drain_available",lightWorker->canDrain()},
               {"pgn_process_running",active},{"pgn_cumulative_tests",observed.value("tests")},
               {"pgn_source_time_ns",observed.value("compute_time_ns")},{"pgn_compute_epoch",lightMining->epoch()},
               {"pgn_clock_namespace",observed.value("ticket_id")},{"pgn_native_min_gap",packet.value("minimum_gap")}};
     observeMiningGaps(lane,gapRates,active,statistics);
     pgn::ui::presentDevice(canvas,lane);
     if(active&&!lightWorker->stopping()&&!pendingControl->isEmpty()){
      pgn::ui::resolveDeviceControl(canvas,device->deviceId,*pendingControl,true,"Computing on the GPU");
      pendingControl->clear();
     }
     pgn->present(pgn::ui::miningCardStates(canvas));
    }
  };
  lightWorker->onStarted=[canvas,lightMining]{
   if(canvas->property("pgn_worker_reconnect_delay_ms").toInt()>0){
    canvas->setProperty("pgn_worker_reconnect_delay_ms",0);
    canvas->setProperty("pgn_worker_reconnect_count",canvas->property("pgn_worker_reconnect_count").toInt()+1);
   }
   lightMining->start();
  };
  lightWorker->onReconnecting=[canvas,lightMining,device,pendingControl,testnetSummary](int delay){
   canvas->setProperty("pgn_worker_reconnect_delay_ms",delay);
   // A restart countdown is a failure of the running miner; a card switch reads it even between two hardware
   // readings. Waiting for this node's gateway passes 0 and is no failure.
   if(delay>0)canvas->setProperty("pgn_switch_launch_failed",true);
   // The ON request stands during the wait, so the card must still offer OFF.
   if(!pendingControl->isEmpty()){
    pgn::ui::resolveDeviceControl(canvas,device->deviceId,*pendingControl,true,testnetSummary->text());
    pendingControl->clear();
   }
   lightMining->stop();
  };
  if(paired)lightWorker->linkName=paired->computer;
  lightWorker->onMessage=[lightMining]{if(lightMining->changed)lightMining->changed();};
  lightWorker->onStopping=[lightMining]{if(lightMining->changed)lightMining->changed();};
  lightWorker->onObservation=[lightWorker,lightMining,paired,state,installedGenesis](const QJsonObject& data){
   if(data.value("work_role")=="audit"){lightMining->presentAudit(data);return;}
   if(!lightMining->present(data,{})){
    if(lightMining->changed)lightMining->changed();
    return;
   }
   using Presentation=pgn::ui::HorizonLightMiningPresentation;
   const auto phase=data.value("phase");
   if(!paired||(phase!="computed"&&phase!="staged"))return;
   // The completed report is durable on the paired worker before network publication.
   const auto ticket=Presentation::nativeTicketId(data.value("ticket_id").toString());
   if(ticket.isEmpty()||!Presentation::retainedReport(state,installedGenesis,data).isEmpty())return;
   // Each worker observation reaches this point while the report is not stored yet, and each
   // fetch starts a remote process on the paired computer. One fetch per ticket at a time;
   // after a failure the next one waits 1 s, then 2 s, 4 s... up to one minute, with jitter.
   // Retries stop once the worker shows another ticket (pgn::app::PairedReportRetry).
   static pgn::app::PairedReportRetry pairedReportRetry;
   if(!pairedReportRetry.mayFetch(ticket,QDateTime::currentMSecsSinceEpoch()))return;
   const auto reportCommand=paired->report(ticket);
   if(!reportCommand)return;
   // Keeps the fetched report; false when it is not valid for this ticket or cannot be saved.
   const auto retain=[state,ticket,lightMining,installedGenesis,data](QJsonObject report,QString error){
     if(!error.isEmpty()||Presentation::reportScope(report,installedGenesis,data).isEmpty())return false;
     const auto tickets=QDir(state).filePath("tickets");
     if(QFileInfo(tickets).isSymLink()||QFileInfo(tickets).isJunction())return false;
     const auto directory=QDir(state).filePath("tickets/"+ticket);
     if(!QDir().mkpath(directory)||QFileInfo(directory).isSymLink()||QFileInfo(directory).isJunction())return false;
     const auto payload=QJsonDocument(report).toJson(QJsonDocument::Compact);
     if(payload.size()>65537)return false;
     QSaveFile file(QDir(directory).filePath("network-report.json"));
     if(!file.open(QIODevice::WriteOnly)||file.write(payload)!=payload.size()||!file.commit())return false;
     const auto current=lightMining->observation();
     if(current.value("ticket_id")==data.value("ticket_id")&&
        current.value("request_id")==data.value("request_id")&&
        current.value("report_root")==data.value("report_root")&&lightMining->changed)
      lightMining->changed();
     return true;
    };
   const auto fetch=[lightWorker,command=*reportCommand](auto consume){
    pgn::engine::localRuntimeQuery(lightWorker,command.program,command.arguments,{},consume);
   };
   pairedReportRetry.started(ticket);
   fetch([ticket,retain,lightMining,data](QJsonObject report,QString error){
    const bool stored=retain(report,error);
    const bool stillCurrent=lightMining->observation().value("ticket_id")==data.value("ticket_id");
    pairedReportRetry.finished(ticket,stored,stillCurrent,QDateTime::currentMSecsSinceEpoch());
   });
  };
  canvas->setProperty("pgn_source_only_control",true);
  canvas->setProperty("pgn_gpu_only_control",true);  // Gold has no CPU controls, even while the GPU worker is unavailable.
  if(lightWorker->configured()){
   const auto resumeWindow=std::make_shared<QElapsedTimer>();resumeWindow->start();
   // Alex, 14 Dec 2026: ON on any GPU card mines on that card (named by its UUID, kept in mining-gpu.txt); one GPU at a time.
   const auto switchTo=std::make_shared<QString>(),switchFrom=std::make_shared<QString>();
   const auto switchStarted=std::make_shared<bool>(false);
   const auto switchRun=std::make_shared<QElapsedTimer>();
   // Voie B (lot 144, Alex 19 Dec 2026): once worker tickets are live on this chain, every other card switched ON
   // mines too, with its own worker and its own ticket under the same identity. The attached card is worker 0.
   auto* cardWorkers=new pgn::app::HorizonCardWorkers(lightWorker,root,state,installedGenesis);
   *gatewayStillUsed=[cpu=QPointer(cpuFleet),first=QPointer(lightWorker),cards=QPointer(cardWorkers)]{
    return (first&&first->running())||(cards&&cards->anyRunning())||(cpu&&!cpu->allStopped());
   };
   const bool cardWorkersLive=!paired&&issuerFreeChain&&pgn::app::workerTicketsFrom(installedGenesis)>0;
   cardWorkers->beforeLaunch=lightWorker->beforeLaunch;cardWorkers->preparingCheckMs=lightWorker->preparingCheckMs;
   cardWorkers->onDiagnostic=[](const QString& id,const QString& event,const QJsonObject& detail){
    if(event=="packet")return;  // progress: it would push the line of a card that stops out of the log
    QJsonObject line{{"device",id},{"event",event}};
    for(const auto* field:{"pid","code","crashed","asked_to_stop","delay_ms"})if(detail.contains(field))line.insert(field,detail.value(field));
    pgn::diagnostics::recordEvent("miner_card_process",line);
   };
   cardWorkers->environment=[root,installedGenesis,state]{
    return pgn::app::lightLaunchEnvironment(root,installedGenesis,state,false,QCoreApplication::applicationDirPath());
   };
   // Each card's packets go through its own presentation (the code of the attached card), then to its own lane:
   // its points reach the cloud of tab 01 like those of the attached card.
   const auto cardViews=std::make_shared<std::map<QString,pgn::ui::HorizonLightMiningPresentation*>>();
   const auto cardView=[cardWorkers,cardViews,canvas,pgn,ticketProgressRail,installedGenesis](const QString& id){
    auto& view=(*cardViews)[id.toLower()];
    if(view)return view;
    auto* created=new pgn::ui::HorizonLightMiningPresentation(cardWorkers);
    view=created;
    created->changed=[created,id,cardWorkers,canvas,pgn,ticketProgressRail,installedGenesis,sequence=qint64{},
                      streamId=QUuid::createUuid().toString(QUuid::WithoutBraces),gapRates=pgn::mining::GapRateWindow{},
                      verifiedRoot=QString{},report=QJsonObject{}]() mutable {
     auto* worker=cardWorkers->worker(id);
     const auto observed=created->observation();
     if(!worker||observed.isEmpty())return;
     // The same packet as the attached card's: its own row in the rail, its finds flying into the cloud, and the
     // tables when this card is the selected one (Alex, 19 Dec 2026).
     const auto reportRoot=observed.value("report_root").toString();
     if(reportRoot!=verifiedRoot){
      report=pgn::ui::HorizonLightMiningPresentation::retainedReport(cardWorkers->stateFolder(id),installedGenesis,observed);
      verifiedRoot=report.isEmpty()?QString{}:reportRoot;
     }
     auto packet=miningViewPacket(observed,report,*created,*worker,id,cardWorkers->summary(id),streamId,sequence+1);
     packet.insert("pgn_card_worker",true);
     ticketProgressRail->present(packet);
     const auto phase=observed.value("phase").toString();
     const bool audit=observed.value("work_role")=="audit";
     const bool retained=phase=="computed"||phase=="staged";
     const bool active=created->active()&&phase=="computing"&&!observed.value("sample_stale").toBool();
     const auto statistics=observed.value("result_scope").toObject().value("statistics").toObject();
     int minimum=0;
     const auto bins=statistics.value("threshold_counts").toObject();
     for(auto it=bins.begin();it!=bins.end();++it){
      bool valid=false;const auto value=it.key().toInt(&valid);
      if(valid&&value>0&&(!minimum||value<minimum))minimum=value;
     }
     FrontierTelemetrySnapshot lane;
     lane.stale=observed.value("sample_stale").toBool();
     lane.authoritative=true;lane.sequence=++sequence;lane.observedUtc=QDateTime::currentDateTimeUtc();
     lane.runId=observed.value("ticket_id").toString();lane.sourceMode="live";lane.gpuUuid=id;
     lane.gpuName=canvas->property("pgn_card_names").toJsonObject().value(id.toLower()).toString();
     lane.state=active?"running":retained?"complete":"idle";lane.terminalSealed=retained;
     lane.producerStatus=lane.state;
     lane.domainStart=observed.value("start").toString();lane.domainEnd=observed.value("end").toString();
     lane.rowsCompleted=observed.value("positions").toString();lane.rowsTotal=observed.value("positions_total").toString();
     const auto start=pgn::wallet::atlasInteger(observed.value("start"));
     if(start>0)lane.numberBits=int(boost::multiprecision::msb(start))+1;
     if(active&&observed.value("gpu_utilization").isDouble())lane.gpuSmUtilPercent=observed.value("gpu_utilization").toDouble();
     if(active&&observed.value("speed_rate").isDouble())lane.e2ePositionsPerSecond=observed.value("speed_rate").toDouble();
     if(active&&observed.value("average_rate").isDouble())lane.e2eWindowPositionsPerSecond=observed.value("average_rate").toDouble();
     if(active&&observed.value("compute_tests_rate").isDouble())lane.powmPerSecond=observed.value("compute_tests_rate").toDouble();
     lane.raw={{"pgn_work_role",audit?"audit":"search"},
               {"pgn_device_enabled",worker->reconnecting()||((active||worker->stopping()||worker->draining())&&created->active())},
               {"pgn_device_draining",worker->draining()},{"pgn_process_running",active},
               {"pgn_cumulative_tests",observed.value("tests")},{"pgn_source_time_ns",observed.value("compute_time_ns")},
               {"pgn_compute_epoch",created->epoch()},{"pgn_clock_namespace",observed.value("ticket_id")},
               {"pgn_card_worker",true}};
     if(minimum)lane.raw.insert("pgn_native_min_gap",minimum);
     observeMiningGaps(lane,gapRates,active,statistics);
     pgn::ui::presentAdditionalDevice(canvas,lane);  // its own lane: the attached card's lane is never replaced
     pgn->present(pgn::ui::miningCardStates(canvas));
    };
    return created;
   };
   cardWorkers->onObservation=[cardView](const QString& id,const QJsonObject& data){
    auto* view=cardView(id);
    if(data.value("work_role")=="audit"){view->presentAudit(data);return;}
    if(!view->present(data,{})&&view->changed)view->changed();
   };
   // Tab 01 with several cards (Alex, 19 Dec 2026): one card is selected, the cloud's output and the tables are
   // its own; a click on another card's body selects it. With one card mining, nothing is selected (as before).
   const auto refreshCardSelection=[cardWorkers,canvas,ticketProgressRail,device]{
    auto chosen=ticketProgressRail->property("pgn_selected_work_source").toString();
    if(!cardWorkers->anyRunning()||(pgn::app::HorizonCardWorkers::gpuId(chosen)&&!cardWorkers->running(chosen))){
     if(!chosen.isEmpty()&&chosen!="GPU")ticketProgressRail->selectWorkSource("GPU");
     chosen="GPU";
    }
    pgn::ui::selectMiningCard(canvas,!cardWorkers->anyRunning()?QString{}:chosen=="GPU"||chosen.isEmpty()?device->deviceId:chosen);
   };
   pgn::ui::bindMiningCardSelection(canvas,[canvas,ticketProgressRail,device](const QString& id){
    const auto source=id.compare(device->deviceId,Qt::CaseInsensitive)==0?QString("GPU"):id;
    if(ticketProgressRail->selectWorkSource(source))pgn::ui::selectMiningCard(canvas,id);
   });
   cardWorkers->onChanged=[cardWorkers,cardView,refreshCardSelection](const QString& id){
    auto* worker=cardWorkers->worker(id);auto* view=cardView(id);
    if(!worker)return;
    if(worker->running()&&!view->active())view->start();
    else if(!worker->running()&&!worker->requested()&&view->active())view->stop();
    else if(view->changed)view->changed();
    refreshCardSelection();
   };
   // A saved GPU resume never expires. After 120 s without a GPU it only says so; it is
   // consumed when mining starts, and cancelled by OFF.
   if(!pendingUpdateResume->isEmpty())QTimer::singleShot(120000,&window,[pendingUpdateResume,status,&window,resumeAfterInterruption,device,isPaired=paired.has_value()]{
    // No GPU after 120 s, or a paired miner whose saved GPU is not its attached one (it never resumes on another GPU):
    // say so; nothing starts on another GPU.
    const bool expired=std::any_of(pendingUpdateResume->cbegin(),pendingUpdateResume->cend(),[device,isPaired](const auto& value){
        const auto choice=value.toObject();
        return choice.value("kind")=="gpu"&&(device->deviceId.isEmpty()||
            (isPaired&&choice.value("device").toString().compare(device->deviceId,Qt::CaseInsensitive)!=0));});
    if(expired){
     const QString message=resumeAfterInterruption?
         QStringLiteral("The GPU could not resume after Horizon was interrupted. Start it from its card."):
         QStringLiteral("The GPU could not resume after the update. Start it from its card.");
     status->setText(message);window.setProperty("pgn_update_resume_error",message);
    }
   });
   const auto requestLightMining=[canvas,lightWorker,device,pendingUpdateResume,&window,recordMiningRequested,switchTo,switchFrom,switchStarted,switchRun,state](bool on,const char* by){
    pgn::diagnostics::recordEvent("mining_request",{{"on",on},{"by",by}});
    // An OFF that does not come from a card switch itself ends the switch, so nothing starts again.
    if(!on&&!QByteArray(by).startsWith("device card switch")&&!switchTo->isEmpty()){
     auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
     intents.insert(*switchTo,QJsonObject{{"wanted",false}});canvas->setProperty("pgn_update_gpu_intents",intents);
     switchTo->clear();switchFrom->clear();*switchStarted=false;switchRun->invalidate();
     // The GPU choice goes back to the attached GPU, so the cancelled one is never picked again.
     if(!device->deviceId.isEmpty()){
      QSaveFile choice(QDir(state).filePath("mining-gpu.txt"));
      if(choice.open(QIODevice::WriteOnly)&&choice.write(device->deviceId.toLatin1()+"\n")>=0)choice.commit();
     }
    }
    const auto id=device->deviceId;
    if(on&&(id.isEmpty()||window.property("pgn_closing").toBool()||window.property("pgn_update_shutdown").toBool()||
            !canvas->property("pgn_vanity_gpu_lease").toString().isEmpty()||!lightWorker->start())){
     pgn::diagnostics::recordEvent("mining_request_refused",{{"by",by}});
     return false;
    }
    if(!id.isEmpty()){
     auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
     intents.insert(id,QJsonObject{{"wanted",on}});
     canvas->setProperty("pgn_update_gpu_intents",intents);
    }
    // This backend owns one GPU. An OFF received before discovery still cancels
    // its saved ON, even when no device id is available yet.
    for(qsizetype i=pendingUpdateResume->size();i-->0;){
     const auto choice=pendingUpdateResume->at(i).toObject();
     // Any mining request, ON or OFF, settles every saved GPU resume (one GPU mines at a time).
     if(choice.value("kind")=="gpu")pendingUpdateResume->removeAt(i);
    }
    if(!on)lightWorker->requestStop();
    recordMiningRequested(by);
    return true;
   };
   const auto localHost=QDir(root).filePath("EngineRuntime/network/horizon-engine-host"
#ifdef _WIN32
                                     ".exe"
#endif
                                     );
   const auto localWorkKey=QDir(state).filePath(QStringLiteral(
#ifdef Q_OS_WIN
       "work-key.dpapi"
#else
       "work-key.secret-ref"
#endif
   ));
   // On a chain without an issuer the miner creates its own protected key when it starts: waiting for the key
   // here would wait forever after every chain change (Robert, 17 Dec 2026).
   const std::function<bool()> firstRunWallet=[localWorkKey,needsLocalWallet=!pairedWallet&&!issuerFreeChain]{return !needsLocalWallet||QFileInfo(localWorkKey).isFile();};
   const auto scanInProgress=std::make_shared<bool>(false);
   auto* hardwareTimer=new QTimer(lightWorker);hardwareTimer->setObjectName("pgn-card-reading");
   hardwareTimer->setInterval(5000);
   const auto closingForRestart=[alive=QPointer<QWidget>(&window),roleTransition]{
    return !alive||alive->property("pgn_closing").toBool()||alive->property("pgn_update_shutdown").toBool()||
           roleTransition->pending(alive->property("pgn_worker_close_epoch").toULongLong());
   };
   const auto readHardware=[closingForRestart,localHost,usesPairedGpu=paired.has_value(),scanInProgress,lightWorker,cardWorkers,cardWorkersLive,lightMining,root,state,installedGenesis,device,canvas,pgn,benchmark,ticketProgressRail,pendingUpdateResume,requestLightMining,resumeWindow,resumeAfterInterruption,firstRunMining,firstRunWallet,switchTo,switchFrom,switchStarted,switchRun,status,recordMiningRequested]{
    if(*scanInProgress||closingForRestart())return;
    const auto paired=usesPairedGpu?pgn::app::horizonC3Executor(state,installedGenesis):std::nullopt;
    if(usesPairedGpu&&!paired){
     pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"gpu_unavailable","Remote GPU settings missing");
     return;
    }
    const auto hardware=paired?paired->hardware():pgn::app::HorizonC3Command{localHost,{"--hardware"}};
    const bool remotelyConfigured=paired&&paired->mining(installedGenesis).has_value();
    if(!QFileInfo(hardware.program).isFile()){
     pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"host_missing","GPU engine file missing");
     return;
    }
    *scanInProgress=true;
    pgn::engine::localRuntimeReading(lightWorker,hardware.program,hardware.arguments,
     [closingForRestart,paired,remotelyConfigured,scanInProgress,lightWorker,lightMining,root,state,installedGenesis,device,canvas,pgn,benchmark,ticketProgressRail,pendingUpdateResume,requestLightMining,resumeWindow,resumeAfterInterruption,firstRunMining,firstRunWallet,switchTo,switchFrom,switchStarted,switchRun,status,recordMiningRequested,cardWorkers,cardWorkersLive](QJsonObject value,QString error){
      *scanInProgress=false;
      // A late sample belongs to the closing instance. Leave every saved GPU for the next one.
      if(closingForRestart())return;
      auto sample=pgn::engine::localHardwareSnapshot(value);
      if(!sample){
       const auto reason=value.value("reason").toString();
       pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"gpu_unavailable",
         error.isEmpty()?(reason.isEmpty()?QString("No GPU answer from the engine"):reason):
         paired?pgn::ui::miningLinkProblem(paired->computer,error):error);
       return;
      }
      if(paired){
       sample->devices.removeIf([&paired](const auto& entry){return entry.deviceId.compare(paired->gpu,Qt::CaseInsensitive)!=0;});
       for(auto& entry:sample->devices)entry.name+=" · "+paired->computer;
      }
      pgn::ui::presentResources(canvas,*sample);
      pgn::ui::presentBenchmarkResources(benchmark,*sample);
      if(paired&&!remotelyConfigured){
       if(sample->devices.isEmpty())
        pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"gpu_unavailable",QString("%1 GPU not detected").arg(paired->computer));
       else
        pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"monitor_only",
          QString("GPU telemetry from %1 · monitor only").arg(paired->computer));
       pgn->present(pgn::ui::miningCardStates(canvas));
       return;
      }
      auto environment=pgn::app::lightLaunchEnvironment(root,installedGenesis,state,false,QCoreApplication::applicationDirPath());
      auto profileGpu=paired?paired->gpu:
        lightWorker->running()?device->deviceId:pgn::app::lightProfileGpu(environment);
      if(!paired&&profileGpu.isEmpty()&&environment.value("PGN_HORIZON_LIGHT_PROFILE").isEmpty()){
       const auto reported=value.value("devices").toArray();
       // Alex, 14 Dec 2026: a GPU is chosen by its UUID, never by its index (indexes change at each reboot).
       // <state>/mining-gpu.txt may name one UUID; otherwise the compatible GPU with the most memory mines.
       // The GPU that was mining before an update or an interruption resumes first (15 Dec 2026: on a
       // computer with two compatible GPUs the biggest one replaced it and its saved resume expired, mining off).
       QString preferred,savedChoice;
       {QFile choice(QDir(state).filePath("mining-gpu.txt"));
        if(choice.open(QIODevice::ReadOnly))savedChoice=QString::fromLatin1(choice.read(128)).trimmed();}
       // Voie B: without mining-gpu.txt, the card that was attached stays attached (Fable audit, finding 6).
       if(savedChoice.isEmpty()&&cardWorkersLive)savedChoice=cardWorkers->rememberedAttached();
       for(const auto& saved:*pendingUpdateResume){
        const auto choice=saved.toObject();
        if(choice.value("kind")!="gpu"||choice.value("device").toString().isEmpty())continue;
        if(preferred.isEmpty())preferred=choice.value("device").toString();
        // Voie B: several cards resume; the attached one (worker 0) stays the saved choice, so no card changes number.
        if(cardWorkersLive&&choice.value("device").toString().compare(savedChoice,Qt::CaseInsensitive)==0){preferred=savedChoice;break;}
       }
       if(preferred.isEmpty())preferred=savedChoice;
       QJsonObject chosen;double chosenMemory=-1;
       for(const auto& row:reported){
        const auto adapter=row.toObject();
        const auto architecture=adapter.value("implementation_architecture").toInt();
        // The engine ships three CUDA worker images, for RTX 30, 40 and 50 (tools/build_native_cuda.py):
        // only a GPU that runs one of them can hold the local Light Miner profile.
        constexpr int shippedWorkerArchitectures[]{86,89,120};
        if(std::find(std::begin(shippedWorkerArchitectures),std::end(shippedWorkerArchitectures),architecture)==std::end(shippedWorkerArchitectures))continue;
        if(cardWorkers->running(adapter.value("id").toString()))continue;  // a card mining with its own worker is never attached too
        if(!preferred.isEmpty()&&adapter.value("id").toString().compare(preferred,Qt::CaseInsensitive)==0){chosen=adapter;break;}
        const double memory=adapter.value("memory_total_bytes").toString().toDouble();
        if(memory>chosenMemory){chosen=adapter;chosenMemory=memory;}
       }
       if(!chosen.isEmpty()){
        profileGpu=chosen.value("id").toString();
        environment.insert("PGN_HORIZON_LIGHT_LOCAL_GPU",profileGpu);
        environment.insert("PGN_HORIZON_LIGHT_LOCAL_ARCH",QString::number(chosen.value("implementation_architecture").toInt()));
       }
      }
      const auto match=std::find_if(sample->devices.cbegin(),sample->devices.cend(),[&profileGpu](const auto& gpu){
       return gpu.deviceId.compare(profileGpu,Qt::CaseInsensitive)==0;
      });
      if(match!=sample->devices.cend()){
       if(cardWorkersLive)cardWorkers->rememberAttached(match->deviceId);
       const bool attached=device->deviceId.isEmpty();
       lightWorker->setNextEnvironment(environment);
       if(!device->deviceId.isEmpty()&&device->deviceId!=match->deviceId)
        canvas->setProperty("pgn_controlled_source_devices",QStringList{});
       *device=*match;
       canvas->setProperty("pgn_managed_source_device",device->deviceId);
       pgn::ui::registerMiningSourceDevice(canvas,device->deviceId);
       // Every local GPU this engine can drive gets a working On/Off button, not only the attached one.
       if(!paired&&environment.value("PGN_HORIZON_LIGHT_PROFILE").isEmpty())for(const auto& row:value.value("devices").toArray()){
        const auto adapter=row.toObject();const auto architecture=adapter.value("implementation_architecture").toInt();
        if(architecture==86||architecture==89||architecture==120)pgn::ui::registerMiningSourceDevice(canvas,adapter.value("id").toString());
       }
       {
        // Voie B: the architecture and the name of every card, for the worker of a card switched ON (by UUID).
        QJsonObject architectures,names;
        for(const auto& row:value.value("devices").toArray()){
         const auto adapter=row.toObject();
         architectures.insert(adapter.value("id").toString().toLower(),adapter.value("implementation_architecture").toInt());
        }
        for(const auto& gpu:sample->devices)names.insert(gpu.deviceId.toLower(),gpu.name);
        canvas->setProperty("pgn_card_architectures",architectures);canvas->setProperty("pgn_card_names",names);
        // Voie B: after an update or a cut, every other card that was mining resumes with its own worker.
        // A card not reported yet keeps its saved choice for a later reading.
        if(cardWorkersLive)for(qsizetype i=pendingUpdateResume->size();i-->0;){
         const auto choice=pendingUpdateResume->at(i).toObject();
         const auto wanted=choice.value("device").toString();
         if(choice.value("kind")!="gpu"||wanted.compare(device->deviceId,Qt::CaseInsensitive)==0)continue;
         const auto architecture=architectures.value(wanted.toLower()).toInt();
         if(!architecture)continue;
         const auto refused=cardWorkers->start(wanted,architecture);
         pgn::diagnostics::recordEvent("mining_card_resumed",{{"device",wanted},{"reason",refused}});
         pendingUpdateResume->removeAt(i);
         // Still asked for: the next update or cut resumes this card too.
         if(refused.isEmpty()){
          auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
          intents.insert(wanted,QJsonObject{{"wanted",true}});canvas->setProperty("pgn_update_gpu_intents",intents);
          recordMiningRequested("card worker resumed");
         }
        }
       }
       pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"ready",{});
       if(attached&&lightMining->changed)lightMining->changed();
       // The saved GPU is chosen first above; when it is not the attached one it cannot mine here (absent, or an explicit
       // profile names another GPU), and the GPU that was mining resumes on the attached GPU rather than staying off.
       // The GPU that was mining resumes on itself; only when it stays absent from this computer past
       // 120 s does mining resume on the attached GPU. A paired miner resumes on its own GPU only.
       bool saved=false;
       for(const auto& entry:*pendingUpdateResume){
        const auto choice=entry.toObject();if(choice.value("kind")!="gpu")continue;
        const auto wanted=choice.value("device").toString();
        if(wanted.compare(device->deviceId,Qt::CaseInsensitive)==0){saved=true;break;}
        if(paired||resumeWindow->elapsed()<120000)continue;
        const auto reported=value.value("devices").toArray();
        if(std::none_of(reported.cbegin(),reported.cend(),[&wanted](const auto& row){
             return row.toObject().value("id").toString().compare(wanted,Qt::CaseInsensitive)==0;})){saved=true;break;}
       }
       const bool switchCrashed=!switchTo->isEmpty()&&*switchStarted&&canvas->property("pgn_switch_launch_failed").toBool();
       if(!switchCrashed&&!switchTo->isEmpty()&&switchTo->compare(device->deviceId,Qt::CaseInsensitive)==0&&lightWorker->running()&&!lightWorker->stopping()){
        // The switch ends only once the miner has run 60 s on the chosen GPU.
        if(!switchRun->isValid())switchRun->start();
        else if(switchRun->elapsed()>=60000){switchTo->clear();switchFrom->clear();*switchStarted=false;switchRun->invalidate();}
       }else if(switchCrashed||(!switchTo->isEmpty()&&!lightWorker->running()&&(!lightWorker->reconnecting()||(*switchStarted&&!lightWorker->preparing())))){
        // Mining never stays off after an ON: it starts on the chosen GPU; when
        // that GPU cannot be attached, or its start is refused, or it fails after launch (the worker restarts it), it
        // goes back once to the GPU that was mining. When that fails too, mining stops and says so: never a loop.
        const bool here=switchTo->compare(device->deviceId,Qt::CaseInsensitive)==0;
        // A restart countdown after a launch is a failure of this GPU (reconnecting() also covers it);
        // waiting for this node's own gateway (preparing) is not.
        const bool failed=switchCrashed||(*switchStarted&&!lightWorker->preparing()&&(lightWorker->restarting()||lightWorker->reconnecting()||!lightWorker->requested()));
        if(here&&!*switchStarted)canvas->setProperty("pgn_switch_launch_failed",false);
        if(here&&!*switchStarted)*switchStarted=requestLightMining(true,switchFrom->isEmpty()?"device card switch back":"device card switch");
        if(failed||!(here&&*switchStarted)){
         pgn::diagnostics::recordEvent("mining_gpu_switch_refused",{{"to",*switchTo},{"mining",device->deviceId},{"back_to",*switchFrom}});
         if(lightWorker->restarting()||lightWorker->requested())requestLightMining(false,"device card switch refused");
         auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
         intents.insert(*switchTo,QJsonObject{{"wanted",false}});canvas->setProperty("pgn_update_gpu_intents",intents);
         const auto back=*switchFrom;
         QSaveFile choice(QDir(state).filePath("mining-gpu.txt"));
         switchRun->invalidate();*switchStarted=false;
         if(!back.isEmpty()&&choice.open(QIODevice::WriteOnly)&&choice.write(back.toLatin1()+"\n")>=0&&choice.commit()){
          *switchTo=back;switchFrom->clear();
          intents.insert(back,QJsonObject{{"wanted",true}});canvas->setProperty("pgn_update_gpu_intents",intents);
          recordMiningRequested("device card switch back");
         }else{
          switchTo->clear();switchFrom->clear();
          status->setText(QStringLiteral("This GPU could not start mining. Start a GPU from its card."));
         }
        }
       }else if(!switchTo->isEmpty()&&switchRun->isValid()&&!lightWorker->running())switchRun->invalidate();
       else if(saved&&!lightWorker->running())requestLightMining(true,resumeAfterInterruption?"resume after interruption":"resume after update");
       // The first-start wish: as soon as the GPU is ready and a receiving address exists.
       else if(firstRunMining->pending()&&!lightWorker->running()&&firstRunWallet()&&
               firstRunMining->due(QDateTime::currentMSecsSinceEpoch()))requestLightMining(true,"first start");
       // Without a receiving address nothing can mine: say so on the ticket rail instead of a bare "Paused"
       // (Alex, WIZZ, 9 Dec 2026: empty tables and no word of what was missing).
       else if(!lightWorker->running()&&!firstRunWallet())
        pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"needs_address","Set up a receiving address to start mining");
      }else{
       if(!lightWorker->running()&&!lightWorker->reconnecting()){
        canvas->setProperty("pgn_controlled_source_devices",QStringList{});
        canvas->setProperty("pgn_managed_source_device",QString{});
        *device=FrontierResourceDevice{};
       }
       pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"gpu_unavailable",
         profileGpu.isEmpty()?QString("No compatible NVIDIA GPU"):QString("Configured GPU not detected"));
      }
      pgn->present(pgn::ui::miningCardStates(canvas));
     });
   };
   QObject::connect(hardwareTimer,&QTimer::timeout,lightWorker,readHardware);
   hardwareTimer->start();QTimer::singleShot(0,lightWorker,readHardware);
   // RR: live GPU numbers on screen 01 once per second, display only; the 5 s path above is unchanged.
   if(!paired)new pgn::app::LiveGpuSampler(canvas,[canvas,pgn]{pgn->present(pgn::ui::miningCardStates(canvas));},lightWorker);
   pgn::ui::bindMiningResourceControls(canvas,[canvas,lightWorker,cardWorkers,cardWorkersLive,device,pendingControl,requestLightMining,switchTo,switchFrom,switchStarted,switchRun,recordMiningRequested,pendingUpdateResume,state,isPaired=paired.has_value(),
       localWorkKey,needsLocalWallet=!pairedWallet&&!issuerFreeChain,major,walletButton,toolsButton,inspectWallet]
       (const QString& deviceId,const QString& id,bool on,int){
    if(on&&deviceId==device->deviceId&&needsLocalWallet&&!QFileInfo(localWorkKey).isFile()){
     pgn::diagnostics::recordEvent("mining_request_refused",{{"by","device card"},{"reason","no receiving address"}});
     pgn::ui::resolveDeviceControl(canvas,deviceId,id,false,"Set up a receiving address to start mining");
     if(pgn::ui::showProtectedWalletReceive(inspectWallet)){
      major->setCurrentWidget(inspectWallet);
      walletButton->setChecked(true);
      toolsButton->show();
     }
     return;
    }
    static const QRegularExpression gpuUuid(QStringLiteral("\\AGPU-[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z"));
    // Voie B: ON on another card mines there too, with its own worker; OFF on it stops only that worker.
    // The attached card keeps every rule below. Before the chain's activation nothing changes (a card switch).
    if((cardWorkersLive||cardWorkers->contains(deviceId))&&!isPaired&&!device->deviceId.isEmpty()
       &&deviceId.compare(device->deviceId,Qt::CaseInsensitive)!=0&&gpuUuid.match(deviceId).hasMatch()){
     if(on){
      const auto architecture=canvas->property("pgn_card_architectures").toJsonObject().value(deviceId.toLower()).toInt();
      const auto refused=cardWorkers->start(deviceId,architecture);
      pgn::diagnostics::recordEvent(refused.isEmpty()?"mining_card_started":"mining_card_refused",{{"device",deviceId},{"reason",refused}});
      pgn::ui::resolveDeviceControl(canvas,deviceId,id,refused.isEmpty(),refused.isEmpty()?QString("Mining on this GPU too"):refused);
      if(!refused.isEmpty())return;
     }else{
      cardWorkers->stop(deviceId);
      pgn::diagnostics::recordEvent("mining_card_stopped",{{"device",deviceId}});
      pgn::ui::resolveDeviceControl(canvas,deviceId,id,true,"Mining is stopped");
     }
     // An update or a cut resumes exactly the cards asked for (the marker holds every card's choice).
     auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
     intents.insert(deviceId,QJsonObject{{"wanted",on}});canvas->setProperty("pgn_update_gpu_intents",intents);
     recordMiningRequested(on?"card worker on":"card worker off");
     return;
    }
    if(on&&deviceId.compare(device->deviceId,Qt::CaseInsensitive)!=0&&gpuUuid.match(deviceId).hasMatch()){
     QSaveFile choice(QDir(state).filePath("mining-gpu.txt"));
     if(!choice.open(QIODevice::WriteOnly)||choice.write(deviceId.toLatin1()+"\n")<0||!choice.commit()){
      pgn::ui::resolveDeviceControl(canvas,deviceId,id,false,"Could not save the GPU choice");return;
     }
     pgn::diagnostics::recordEvent("mining_gpu_switch",{{"to",deviceId},{"from",device->deviceId}});
     // A card choice settles every saved GPU resume: the user's latest choice wins.
     for(qsizetype i=pendingUpdateResume->size();i-->0;)
      if(pendingUpdateResume->at(i).toObject().value("kind")=="gpu")pendingUpdateResume->removeAt(i);
     // The way back exists only to a GPU that was mining or asked to mine, and a miner waiting in
     // its restart countdown is stopped too, so it cannot start again on the previous GPU.
     const bool wasMining=!lightWorker->stopping()&&(lightWorker->running()||lightWorker->requested()||lightWorker->restarting());
     if(switchTo->isEmpty())*switchFrom=wasMining?device->deviceId:QString{};
     else if(switchTo->compare(deviceId,Qt::CaseInsensitive)!=0){
      auto previous=canvas->property("pgn_update_gpu_intents").toJsonObject();
      previous.insert(*switchTo,QJsonObject{{"wanted",false}});canvas->setProperty("pgn_update_gpu_intents",previous);
     }
     *switchTo=deviceId;*switchStarted=false;switchRun->invalidate();
     if(wasMining)requestLightMining(false,"device card switch");
     // An update or a cut during the switch resumes mining on the chosen GPU.
     auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
     intents.insert(deviceId,QJsonObject{{"wanted",true}});canvas->setProperty("pgn_update_gpu_intents",intents);
     recordMiningRequested("device card switch");
     pgn::ui::resolveDeviceControl(canvas,deviceId,id,true,"Mining moves to this GPU");return;
    }
    if(on&&deviceId.compare(device->deviceId,Qt::CaseInsensitive)==0){
     // ON on the attached GPU: the latest choice wins; a pending switch ends and this GPU is the saved choice.
     if(!switchTo->isEmpty()){
      auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
      intents.insert(*switchTo,QJsonObject{{"wanted",false}});canvas->setProperty("pgn_update_gpu_intents",intents);
      switchTo->clear();switchFrom->clear();*switchStarted=false;switchRun->invalidate();
     }
     // Best effort and local GPUs only: a paired miner keeps its own choice, and ON never fails on this file (M1 decies).
     if(!isPaired&&gpuUuid.match(deviceId).hasMatch()){
      QSaveFile choice(QDir(state).filePath("mining-gpu.txt"));
      if(choice.open(QIODevice::WriteOnly)&&choice.write(deviceId.toLatin1()+"\n")>=0)choice.commit();
     }
    }
    if(!on&&!switchTo->isEmpty()&&deviceId.compare(*switchTo,Qt::CaseInsensitive)==0){
     // OFF on the GPU a switch is moving to cancels the switch: mining stays off, as asked.
     pgn::diagnostics::recordEvent("mining_gpu_switch_cancelled",{{"to",*switchTo}});
     for(qsizetype i=pendingUpdateResume->size();i-->0;)
      if(pendingUpdateResume->at(i).toObject().value("kind")=="gpu")pendingUpdateResume->removeAt(i);
     // The GPU choice goes back to the attached GPU, so the cancelled one is never picked again.
     if(!device->deviceId.isEmpty()){
      QSaveFile choice(QDir(state).filePath("mining-gpu.txt"));
      if(choice.open(QIODevice::WriteOnly)&&choice.write(device->deviceId.toLatin1()+"\n")>=0)choice.commit();
     }
     switchTo->clear();switchFrom->clear();*switchStarted=false;switchRun->invalidate();
     auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
     intents.insert(deviceId,QJsonObject{{"wanted",false}});canvas->setProperty("pgn_update_gpu_intents",intents);
     if(lightWorker->running()||lightWorker->requested()||lightWorker->restarting())requestLightMining(false,"device card switch cancelled");
     else recordMiningRequested("device card switch cancelled");
     pgn::ui::resolveDeviceControl(canvas,deviceId,id,true,"Mining is stopped");return;
    }
    // The attached GPU counts among the four of the identity like the others.
    if(on&&deviceId==device->deviceId&&!lightWorker->running()&&!lightWorker->requested()&&cardWorkers->full()){
     pgn::ui::resolveDeviceControl(canvas,deviceId,id,false,pgn::app::HorizonCardWorkers::fullMessage());return;
    }
    if(deviceId!=device->deviceId||!requestLightMining(on,"device card")){
     pgn::ui::resolveDeviceControl(canvas,deviceId,id,false,"No miner is attached to this GPU");return;
    }
    if(!on&&!lightWorker->running()){
     pgn::ui::resolveDeviceControl(canvas,deviceId,id,true,"Mining is stopped");return;
    }
    *pendingControl=id;
   });
   // Off menu, "Stop after this ticket" (19 Dec 2026): the card's worker finishes its ticket and taken audits, then ends.
   pgn::ui::bindMiningDrain(canvas,[lightWorker,cardWorkers,device,canvas,pendingUpdateResume,recordMiningRequested,switchTo,switchFrom,switchStarted,switchRun,state](const QString& deviceId){
    if(deviceId.compare(device->deviceId,Qt::CaseInsensitive)!=0&&cardWorkers->contains(deviceId)){
     // Voie B: "Stop after this ticket" on another card stops only its worker, after its ticket.
     const bool asked=cardWorkers->drain(deviceId);
     if(asked){
      pgn::diagnostics::recordEvent("mining_drain_requested",{{"device",deviceId}});
      auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
      intents.insert(deviceId,QJsonObject{{"wanted",false}});canvas->setProperty("pgn_update_gpu_intents",intents);
      recordMiningRequested("stop after this ticket");
     }
     return asked;
    }
    if(deviceId.compare(device->deviceId,Qt::CaseInsensitive)!=0||!lightWorker->requestDrain())return false;
    pgn::diagnostics::recordEvent("mining_drain_requested",{{"device",deviceId}});
    // The user asked to stop: recorded now, as an OFF is, so neither an update nor a restart of Horizon starts
    // mining again after the last ticket (Fable audit 19 Dec 2026, B2). A pending card switch ends too.
    if(!switchTo->isEmpty()){
     switchTo->clear();switchFrom->clear();*switchStarted=false;switchRun->invalidate();
     QSaveFile choice(QDir(state).filePath("mining-gpu.txt"));
     if(choice.open(QIODevice::WriteOnly)&&choice.write(device->deviceId.toLatin1()+"\n")>=0)choice.commit();
    }
    auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
    intents.insert(device->deviceId,QJsonObject{{"wanted",false}});
    canvas->setProperty("pgn_update_gpu_intents",intents);
    for(qsizetype i=pendingUpdateResume->size();i-->0;)
     if(pendingUpdateResume->at(i).toObject().value("kind")=="gpu")pendingUpdateResume->removeAt(i);
    recordMiningRequested("stop after this ticket");
    return true;
   });
   startOwned=[requestLightMining](const QString& id){
    return QJsonObject{{"request_id",id},{"request_delivered",requestLightMining(true,"local command")}};
   };
   stopOwned=[requestLightMining](const QString& id){
    return QJsonObject{{"request_id",id},{"request_delivered",requestLightMining(false,"local command")}};
   };
   auto closing=std::make_shared<bool>(false);
   lightWorker->canReconnect=[canvas,&window]{
    return !window.property("pgn_closing").toBool()&&!window.property("pgn_update_shutdown").toBool()&&
           canvas->property("pgn_vanity_gpu_lease").toString().isEmpty();
   };
   cardWorkers->attachedDevice=[device]{return device->deviceId;};
   cardWorkers->attachedMining=[lightWorker]{return lightWorker->running()||lightWorker->requested();};
   cardWorkers->canReconnect=[&window]{
    return !window.property("pgn_closing").toBool()&&!window.property("pgn_update_shutdown").toBool();
   };
   // Horizon closes once the attached worker and every card worker have ended.
   cardWorkers->onAllStopped=[closing,closeOwned,lightWorker]{if(*closing&&!lightWorker->running())closeOwned();};
   lightWorker->onFinished=[closing,closeOwned,lightMining,lightWorker,cardWorkers,canvas,device,pendingControl,testnetSummary]{
    canvas->setProperty("pgn_worker_reconnect_delay_ms",0);
    if(!pendingControl->isEmpty()){
     const auto phase=lightMining->observation().value("phase").toString();
     const auto detail=testnetSummary->text();
     const bool applied=phase=="computed"||phase=="staged"||detail=="Light Miner stopped";
     pgn::ui::resolveDeviceControl(canvas,device->deviceId,*pendingControl,applied,detail);
     pendingControl->clear();
    }
    lightMining->stop();if(*closing&&!cardWorkers->anyRunning())closeOwned();
   };
   new pgn::ui::MiningWorkerCloseGuard(&window,[lightWorker,cardWorkers,closing]{
    if(!lightWorker->running()&&!cardWorkers->anyRunning()){lightWorker->requestStop();return true;}
    pgn::diagnostics::recordEvent("mining_request",{{"on",false},{"by","closing Horizon"}});
    *closing=true;cardWorkers->stopAll();
    if(lightWorker->running())lightWorker->requestStop(true);
    return false;
   });
   if(issuerFreeChain&&useLocalCore&&!paired&&gatewayStatus){
    // Full Node mining uses this worker on both platforms. Wait before
    // requesting a stop, never after the process that opens reports exits.
    new pgn::ui::MiningAuditClose(&window,
     // Voie B: another card mining with the attached one OFF still owns Golds to open (Fable audit, finding 5).
     [lightWorker,cardWorkers]{return (lightWorker->running()&&!lightWorker->stopping())||cardWorkers->anyRunning();},
     [gatewayStatus](auto consume){gatewayStatus->readOpenAuditsPending(std::move(consume));},
     [status,canvas](const QString& text){
      status->setText(text);canvas->setProperty("pgn_application_close_status",text);
     },closeOwned);
   }
  }else{
   testnetSummary->setText("The Light Miner worker is missing from this Horizon installation.");
   pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"light_unavailable","Miner file missing");
  }
  if(lightMining->changed)lightMining->changed();
 }
 if(testnetMode&&!goldOnlyTestnet){
  using GpuControl=std::function<void(const QString&,bool)>;
  auto gpuControls=std::make_shared<QHash<QString,GpuControl>>();
  auto* updateResumeTimer=new QTimer(&window);updateResumeTimer->setInterval(500);
  const auto updateResumeStarted=std::make_shared<QElapsedTimer>();updateResumeStarted->start();
  const auto reopenCpuAfterAbort=std::make_shared<bool>(false);
  QObject::connect(updateResumeTimer,&QTimer::timeout,&window,[pendingUpdateResume,gpuControls,cpuFleet,canvas,status,updateResumeTimer,updateResumeStarted,reopenCpuAfterAbort,&window]{
   if(window.property("pgn_closing").toBool()||window.property("pgn_update_shutdown").toBool()){updateResumeTimer->stop();return;}
   if(*reopenCpuAfterAbort){
    if(!cpuFleet->reopenAfterAbortedUpdate()){
     if(updateResumeStarted->elapsed()>120000){updateResumeTimer->stop();const QString error="Previous CPU controllers have not closed; automatic update recovery is waiting for their owners.";status->setText(error);window.setProperty("pgn_update_resume_error",error);}
     return;
    }
    *reopenCpuAfterAbort=false;
   }
   for(qsizetype index=pendingUpdateResume->size();index-->0;){const auto row=pendingUpdateResume->at(index).toObject();const auto device=row.value("device").toString();
    if(row.value("kind")=="cpu"){if(cpuFleet->restoreAfterUpdate(device,row.value("threads").toInt()))pendingUpdateResume->removeAt(index);}
    else{const auto control=gpuControls->constFind(device.toLower());if(control!=gpuControls->cend()&&canvas->property("pgn_vanity_gpu_lease").toString().isEmpty()){pendingUpdateResume->removeAt(index);(*control)("update-resume:"+QUuid::createUuid().toString(QUuid::Id128),true);}}
   }
   canvas->setProperty("pgn_update_resume_pending",*pendingUpdateResume);
   if(pendingUpdateResume->isEmpty())updateResumeTimer->stop();
   else if(updateResumeStarted->elapsed()>120000){updateResumeTimer->stop();const QString error="Some devices could not resume after the update. Check their cards and start them manually.";status->setText(error);window.setProperty("pgn_update_resume_error",error);}
  });
  auto* abortResume=new pgn::ui::MiningUpdateAbortResume(&window);
  abortResume->onAbort=[pendingUpdateResume,canvas,status,updateResumeTimer,updateResumeStarted,reopenCpuAfterAbort,&window]{
   if(!window.property("pgn_update_abort_resume_ready").toBool())return;
   window.setProperty("pgn_update_abort_resume_ready",false);
   try{
    const auto recorded=pgn::update::takeMiningUpdateResume(window.property("pgn_update_data_root").toString(),window.property("pgn_update_genesis").toString(),true);
    for(const auto& choice:*pendingUpdateResume)if(!recorded.contains(choice))throw std::runtime_error("Update recovery choices no longer match their saved scope");
   }catch(const std::exception& error){*pendingUpdateResume={};const auto message=QString::fromUtf8(error.what());status->setText(message);window.setProperty("pgn_update_resume_error",message);return;}
   canvas->setProperty("pgn_update_resume_pending",*pendingUpdateResume);*reopenCpuAfterAbort=true;updateResumeStarted->restart();updateResumeTimer->start();
  };
  if(!pendingUpdateResume->isEmpty())updateResumeTimer->start();
  auto ownedGpuSelected=std::make_shared<bool>(false);
  pgn::ui::bindMiningDrain(canvas,{});
  pgn::ui::bindMiningResourceControls(canvas,[canvas,cpuFleet,gpuControls,pendingUpdateResume,recordMiningRequested](const QString& device,const QString& id,bool on,int percent){
   for(qsizetype i=pendingUpdateResume->size();i-->0;)if(pendingUpdateResume->at(i).toObject().value("device").toString().compare(device,Qt::CaseInsensitive)==0)pendingUpdateResume->removeAt(i);
   [&]{
    if(cpuFleet->control(device,id,on,percent))return;
    if(on&&!canvas->property("pgn_vanity_gpu_lease").toString().isEmpty()){pgn::ui::resolveDeviceControl(canvas,device,id,false,"GPU reserved by the vanity search");return;}
    const auto found=gpuControls->constFind(device.toLower());
    if(found==gpuControls->cend()){pgn::ui::resolveDeviceControl(canvas,device,id,false,"No qualified local worker is attached");return;}
    (*found)(id,on);
   }();
   recordMiningRequested("device card");
  });
   const auto attachWorker=[&window,closeOwned,&startOwned,&stopOwned,ownedGpuSelected,
#ifdef _WIN32
   &bridge,&hardwareMonitor,
#endif
   canvas,hardwareNotice,cpuFleet,ticketProgressRail,miningResults,records,testnetSummary,testnetProgress,pgn,status,gpuControls,inspectWallet,toolsButton,pendingUpdateResume,recordMiningRequested](const QJsonObject& profile,QPushButton* miningToggle){
   const auto device=profile.value("gpu_uuid").toString();
   if(device.isEmpty()||gpuControls->contains(device.toLower()))return;
   pgn::ui::registerMiningSourceDevice(canvas,device);
   auto* stream=new QProcess(&window);auto* processDiagnostics=new pgn::ui::MiningProcessDiagnostics(canvas,stream,device);
    processDiagnostics->failure=[canvas,status,ticketProgressRail](const QString& reason){status->setText(reason);pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"miner_failed",reason);};QStringList arguments;for(const auto& value:profile.value("arguments").toArray())arguments.append(value.toString());
#ifdef _WIN32
   const auto hardware=profile.value("hardware_endpoint").toObject();
   if(!hardware.isEmpty()){
    pgn::mining::SshObservationEndpoint endpoint;
    endpoint.executable=profile.value("program").toString();endpoint.keyFile=hardware.value("key_file").toString();
    endpoint.host=hardware.value("host").toString();endpoint.user=hardware.value("user").toString();endpoint.port=quint16(hardware.value("port").toInt());endpoint.hostKeyAlias=hardware.value("host_key_alias").toString();
    hardwareMonitor=std::make_unique<pgn::mining::NativeHardwareMonitor>(endpoint,&bridge);
    hardwareMonitor->onAvailability=[hardwareNotice](bool available,const QString& error){hardwareNotice->setText(available?"GPU TELEMETRY CONNECTED":"GPU TELEMETRY UNAVAILABLE");hardwareNotice->setToolTip(error);};
    hardwareMonitor->start();
   }
#endif
   auto* connectionRecovery=new pgn::mining::NetworkControllerRecovery(stream,&window);
   // A transport warning is independent of genuine audit, ticket and control frames.
   auto applyMiningIntent=std::make_shared<std::function<void(bool)>>();
   auto networkMode=std::make_shared<bool>(false);auto pendingNetwork=std::make_shared<bool>(false);auto stopRequested=std::make_shared<bool>(false);auto pendingCard=std::make_shared<QStringList>();auto presentationSequence=std::make_shared<qint64>(0);auto gapRates=std::make_shared<pgn::mining::GapRateWindow>();
   gpuControls->insert(device.toLower(),[canvas,device,miningToggle,pendingCard,ticketProgressRail,applyMiningIntent](const QString& id,bool on){
    if(on&&!canvas->property("pgn_vanity_gpu_lease").toString().isEmpty()){pgn::ui::resolveDeviceControl(canvas,device,id,false,"GPU reserved by the vanity search");return;}
    *pendingCard={device,id,on?QString("on"):QString("off")};canvas->setProperty("pgn_network_desired_on",on);
    auto frame=canvas->property("pgn_network_ticket_frame").toJsonObject();frame.insert("phase",on?"Starting":"Stopping");ticketProgressRail->present(frame);(*applyMiningIntent)(on);
   });
   canvas->setProperty("pgn_local_gpu_profiles",gpuControls->size());
   pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"ready","Prepared; computation waits for user ON");
   stream->setProgram(profile.value("program").toString());stream->setArguments(pgn::mining::workerControlArguments(stream->program(),arguments));stream->setProcessChannelMode(QProcess::SeparateChannels);
   const auto sendPublicProfile=[stream,networkMode,toolsButton]{
    if(!*networkMode||stream->state()!=QProcess::Running||!toolsButton->property("pgn_public_profile_saved").toBool())return;
    // Only the published name goes to the miner (reports carry it), never the text being typed.
    QSettings stored;const auto published=pgn::ui::confirmedSocialProfileName(stored);
    const auto command=pgn::ui::publicProfileControl(published.isEmpty()?QStringLiteral("PGN"):published);
    if(!command.isEmpty())stream->write(command);
   };
   QObject::connect(stream,&QProcess::started,stream,sendPublicProfile);
   if(auto* field=toolsButton->findChild<QLineEdit*>("pgn-public-profile-name"))QObject::connect(field,&QLineEdit::textChanged,stream,[sendPublicProfile](const QString&){sendPublicProfile();});
   if(auto* save=toolsButton->findChild<QPushButton*>("pgn-public-profile-save"))QObject::connect(save,&QPushButton::clicked,stream,sendPublicProfile);
   auto buffer=std::make_shared<QByteArray>();
    QObject::connect(stream,&QProcess::stateChanged,&window,[canvas,stream,device](QProcess::ProcessState state){canvas->setProperty("pgn_worker_stream_state",int(state));canvas->setProperty("pgn_worker_stream_pid",qint64(stream->processId()));auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();auto entry=intents.value(device).toObject();entry.insert("running",state==QProcess::Running);intents.insert(device,entry);canvas->setProperty("pgn_update_gpu_intents",intents);});
   QObject::connect(stream,&QProcess::errorOccurred,&window,[canvas,stream,processDiagnostics](QProcess::ProcessError error){if(processDiagnostics->expectedObserverReplacement()&&error==QProcess::Crashed)return;canvas->setProperty("pgn_worker_stream_error",stream->errorString().left(400));});
    QObject::connect(stream,&QProcess::readyReadStandardOutput,&window,[stream,buffer,profile,cpuFleet,miningResults,records,testnetSummary,testnetProgress,pgn,miningToggle,networkMode,stopRequested,canvas,pendingCard,presentationSequence,ticketProgressRail,gapRates,connectionRecovery,status,toolsButton,processDiagnostics]{
    const auto received=stream->readAllStandardOutput();canvas->setProperty("pgn_worker_stream_bytes",canvas->property("pgn_worker_stream_bytes").toLongLong()+received.size());buffer->append(received);if(buffer->size()>4194304){buffer->clear();testnetSummary->setText("The mining engine sent more status than this window can show; the display was reset");return;}
    while(buffer->contains('\n')){const auto newline=buffer->indexOf('\n');const auto line=buffer->left(newline);buffer->remove(0,newline+1);auto packet=QJsonDocument::fromJson(line).object();if(pgn::ui::presentPublicProfileStatus(toolsButton,packet))continue;
     pgn::ui::presentPublicMiningAccess(toolsButton,packet.value("network_admission").toObject());if(cpuFleet->packet(stream,packet))continue;processDiagnostics->packet(packet);cpuFleet->minerReady(stream);
     canvas->setProperty("pgn_worker_stream_packets",canvas->property("pgn_worker_stream_packets").toLongLong()+1);canvas->setProperty("pgn_worker_stream_phase",packet.value("phase").toString());canvas->setProperty("pgn_worker_stream_notice",packet.value("message").toString().left(400));
     {auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();const auto device=profile.value("gpu_uuid").toString();auto entry=intents.value(device).toObject();entry.insert("phase",packet.value("phase"));intents.insert(device,entry);canvas->setProperty("pgn_update_gpu_intents",intents);}
     const bool sourceFresh=packet.value("source_stale").isBool()&&!packet.value("source_stale").toBool();
     const auto observedPhase=packet.value("phase").toString();
     connectionRecovery->phase(observedPhase,sourceFresh&&!observedPhase.isEmpty()&&packet.value("schema")=="PGN_HORIZON_MINING_VIEW_V1");
     const auto controlPhase=pgn::mining::networkControlPhase(packet.value("phase").toString().toStdString(),connectionRecovery->wanted(),connectionRecovery->needsAttention(),sourceFresh);
     if(controlPhase.suppressPresentation)continue;
     if(controlPhase.acknowledgeOff)connectionRecovery->stopConfirmed();
     const bool showTicket=ticketProgressRail->workSource()=="GPU";
     if(packet.value("schema")!="PGN_HORIZON_MINING_VIEW_V1"){auto phaseFrame=canvas->property("pgn_network_ticket_frame").toJsonObject();phaseFrame.insert("phase",packet.value("phase").toString("Starting"));phaseFrame.insert("message",packet.value("message"));phaseFrame=pgn::ui::currentAssignmentPresentation(phaseFrame);canvas->setProperty("pgn_network_ticket_frame",phaseFrame);ticketProgressRail->present(phaseFrame);if(controlPhase.acknowledgeOff){*stopRequested=false;const QSignalBlocker block(miningToggle);miningToggle->setChecked(false);miningToggle->setEnabled(true);if(!pendingCard->isEmpty()&&pendingCard->at(2)=="off"){pgn::ui::resolveDeviceControl(canvas,pendingCard->at(0),pendingCard->at(1),true,"GPU released after checkpoint");pendingCard->clear();}}if(showTicket)testnetSummary->setText(packet.value("message").toString("Starting · waiting for the first coherent worker checkpoint"));if(packet.value("phase")=="Needs attention"){const QSignalBlocker block(miningToggle);miningToggle->setChecked(false);miningToggle->setEnabled(true);miningToggle->setText("Start mining");*stopRequested=false;if(!pendingCard->isEmpty()){pgn::ui::resolveDeviceControl(canvas,pendingCard->at(0),pendingCard->at(1),false,packet.value("message").toString());pendingCard->clear();}}continue;}
     packet=pgn::ui::currentAssignmentPresentation(packet);
     if(packet.value("title").toString().isEmpty())packet.insert("title","Network ticket");
     const auto phase=packet.value("phase").toString();const bool active=phase=="Searching";if((active||phase=="Paused")&&!packet.value("source_stale").toBool()){if(canvas->property("pgn_local_runtime_stage")=="miner_failed")pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"ready",{});const QString connected=active?QString("Mining controller connected · Core verifies network state"):QString("Mining paused");if(status->text()!=connected)status->setText(connected);}if(*networkMode){const QSignalBlocker block(miningToggle);if(*stopRequested&&phase!="Paused"){miningToggle->setChecked(false);miningToggle->setEnabled(false);miningToggle->setText("Stopping…");}else{*stopRequested=false;miningToggle->setEnabled(true);const bool on=phase!="Paused"&&phase!="Needs attention";miningToggle->setChecked(on);miningToggle->setText(on?"Stop mining":"Start mining");}}const auto rate=[](QJsonValue value){return value.isDouble()?QString::number(value.toDouble()/1e9,'f',0)+" Gpos/s":QString("—");};
     canvas->setProperty("pgn_network_ticket_frame",packet);ticketProgressRail->present(packet);
     FrontierTelemetrySnapshot lane;lane.authoritative=true;lane.stale=packet.value("source_stale").toBool();lane.sequence=++*presentationSequence;lane.observedUtc=QDateTime::fromString(packet.value("observed_utc").toString(),Qt::ISODateWithMs);lane.runId=packet.value("ticket_id").toString();lane.sourceMode="live";lane.state=active?"running":phase=="Report ready"?"complete":"stopped";lane.terminalSealed=phase=="Report ready";lane.gpuUuid=profile.value("gpu_uuid").toString();lane.gpuName=profile.value("device_name").toString();lane.domainStart=packet.value("start").toString();lane.domainEnd=packet.value("end").toString();lane.domainCurrent=packet.value("current").toString();lane.rowsCompleted=packet.value("positions").toString();lane.rowsTotal=packet.value("positions_total").toString();lane.numberBits=packet.value("bits").toInt();
     if(active){if(packet.value("speed_rate").isDouble())lane.e2ePositionsPerSecond=packet.value("speed_rate").toDouble();if(packet.value("average_rate").isDouble())lane.e2eWindowPositionsPerSecond=packet.value("average_rate").toDouble();if(packet.value("compute_tests_rate").isDouble())lane.powmPerSecond=packet.value("compute_tests_rate").toDouble();}lane.raw.insert("pgn_work_role",packet.value("work_role"));lane.raw.insert("pgn_cumulative_tests",packet.value("tests"));lane.raw.insert("pgn_source_time_ns",packet.value("compute_time_ns"));lane.raw.insert("pgn_clock_namespace",packet.value("ticket_id"));lane.raw.insert("pgn_compute_epoch",packet.value("compute_epoch"));bool ageOk=false;const auto sourceAge=packet.value("source_age_ns").toString().toULongLong(&ageOk);if(ageOk)pgn::mining::stampSourceAge(lane.raw,sourceAge,0,pgn::mining::receiptMonotonicNs());
     observeMiningGaps(lane,*gapRates,active,packet.value("scopes").toObject().value("ticket").toObject().value("statistics").toObject());
     lane.raw.insert("pgn_device_enabled",*networkMode&&miningToggle->isChecked()&&phase!="Paused"&&phase!="Needs attention");lane.raw.insert("pgn_process_running",active);lane.raw.insert("pgn_native_min_gap",QString::number(packet.value("minimum_gap").toInt()));pgn::ui::presentDevice(canvas,lane);canvas->update();
     if(!pendingCard->isEmpty()&&((pendingCard->at(2)=="on"&&controlPhase.acknowledgeOn)||(pendingCard->at(2)=="off"&&controlPhase.acknowledgeOff))){pgn::ui::resolveDeviceControl(canvas,pendingCard->at(0),pendingCard->at(1),true,phase);pendingCard->clear();}
     if(showTicket)testnetSummary->setText(QString("%1 · %2    |    Speed %3    |    60 s average %4").arg(profile.value("device_name").toString(),*stopRequested?QString("Stopping · saving progress"):phase,rate(packet.value("speed_rate")),rate(packet.value("average_rate"))));
     const double width=packet.value("positions_total").toString().toDouble();const double positions=packet.value("positions").toString().toDouble();if(width>0)testnetProgress->setValue(std::clamp(int(1000*positions/width),0,1000));
     pgn->present(pgn::ui::miningCardStates(canvas));
    }
   });
   QObject::connect(stream,&QProcess::readyReadStandardError,&window,[stream,status,processDiagnostics]{const auto error=stream->readAllStandardError();if(!error.isEmpty()){processDiagnostics->standardError(error);status->setText(pgn::ui::diagnosticStatusText(QString::fromUtf8(error).right(600)));}});
   const auto startNetwork=[stream,buffer,profile,cpuFleet,networkMode,pendingNetwork,testnetSummary,connectionRecovery,stopRequested,processDiagnostics]{if(stream->state()!=QProcess::NotRunning)return;connectionRecovery->launching();*stopRequested=!connectionRecovery->wanted();buffer->clear();QStringList args;for(const auto& value:profile.value("network_arguments").toArray())args.append(value.toString());if(args.isEmpty()){testnetSummary->setText("Mining controller is not configured");return;}*networkMode=true;*pendingNetwork=false;cpuFleet->attachMiner(stream);stream->setArguments(pgn::mining::workerControlArguments(stream->program(),args));processDiagnostics->launching("network");stream->start();testnetSummary->setText("Starting · requesting an automatic network ticket");};
   QObject::connect(stream,&QProcess::finished,&window,[testnetSummary,pgn,canvas,pendingNetwork,startNetwork,miningToggle,networkMode,connectionRecovery,cpuFleet,stream](int,QProcess::ExitStatus){cpuFleet->disconnected(stream);*networkMode=false;if(*pendingNetwork){startNetwork();return;}testnetSummary->setText(connectionRecovery->needsAttention()?QString("Mining controller needs attention · checkpoint retained"):QString("Reconnecting · saved ticket retained"));pgn->present(pgn::ui::miningCardStates(canvas));const QSignalBlocker block(miningToggle);miningToggle->setChecked(false);miningToggle->setEnabled(true);miningToggle->setText("Start mining");});
   *applyMiningIntent=[stream,networkMode,pendingNetwork,startNetwork,testnetSummary,miningToggle,stopRequested,canvas,connectionRecovery,device,processDiagnostics](bool on){
     processDiagnostics->intent(on);
    if(on&&!canvas->property("pgn_vanity_gpu_lease").toString().isEmpty()){const QSignalBlocker block(miningToggle);miningToggle->setChecked(false);testnetSummary->setText("GPU reserved by the vanity search");return;}
    {const QSignalBlocker blocked(miningToggle);miningToggle->setChecked(on);}
    const bool newStop=!on&&*networkMode&&!*stopRequested;
    connectionRecovery->intent(on,newStop);canvas->setProperty("pgn_network_desired_on",on);
    {auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();auto entry=intents.value(device).toObject();entry.insert("wanted",on);intents.insert(device,entry);canvas->setProperty("pgn_update_gpu_intents",intents);}
    miningToggle->setText(on?"Stop mining":"Stopping…");if(on)*stopRequested=false;if(!on){*stopRequested=true;*pendingNetwork=false;miningToggle->setEnabled(false);}
    if(stream->state()==QProcess::NotRunning){connectionRecovery->restartIfClosed();return;}
    if(on&&!*networkMode){*pendingNetwork=true;if(stream->state()==QProcess::NotRunning)startNetwork();else{processDiagnostics->replacingObserver();stream->kill();}return;}
    if(*networkMode&&stream->state()==QProcess::Running){stream->write(on?"{\"action\":\"resume\"}\n":"{\"action\":\"pause\"}\n");testnetSummary->setText(on?"Starting · resuming the saved checkpoint":"Stopping · saving the current checkpoint");}
   };
   QObject::connect(miningToggle,&QPushButton::toggled,&window,[applyMiningIntent,pendingUpdateResume,device,recordMiningRequested](bool on){for(qsizetype i=pendingUpdateResume->size();i-->0;)if(pendingUpdateResume->at(i).toObject().value("device").toString().compare(device,Qt::CaseInsensitive)==0)pendingUpdateResume->removeAt(i);(*applyMiningIntent)(on);recordMiningRequested("mining button");});
   if(!*ownedGpuSelected){
    *ownedGpuSelected=true;
    // The same normal controller as the visible ON/OFF control, with no
    // navigation, synthetic mouse event, focus change or CPU control.
    const auto requestMining=[&window,canvas,miningToggle,applyMiningIntent,device,pendingUpdateResume,recordMiningRequested](const QString& id,bool on){
     if(window.property("pgn_closing").toBool())return QJsonObject{{"request_delivered",false},{"error","Application is closing"}};
     if(on&&!canvas->property("pgn_vanity_gpu_lease").toString().isEmpty())return QJsonObject{{"request_delivered",false},{"error","GPU reserved by vanity search"}};
     if(on&&!miningToggle->isEnabled())return QJsonObject{{"request_delivered",false},{"error","Mining control transition is pending"}};
     for(qsizetype i=pendingUpdateResume->size();i-->0;)if(pendingUpdateResume->at(i).toObject().value("device").toString().compare(device,Qt::CaseInsensitive)==0)pendingUpdateResume->removeAt(i);
     (*applyMiningIntent)(on);
     recordMiningRequested("local command");
     return QJsonObject{{"request_id",id},{"request_delivered",canvas->property("pgn_network_desired_on").toBool()==on},
       {"device_id",device},{"requested_enabled",on},{"scope","DELIVERED_TO_NORMAL_MINER_NOT_PHYSICAL_ACK"}};
    };
    startOwned=[requestMining](const QString& id){return requestMining(id,true);};
    stopOwned=[requestMining](const QString& id){return requestMining(id,false);};
   }
   connectionRecovery->mayReconnect=[&window,canvasGuard=QPointer<QWidget>(canvas)]{return canvasGuard&&!window.property("pgn_closing").toBool()&&canvasGuard->property("pgn_vanity_gpu_lease").toString().isEmpty();};
   connectionRecovery->reconnect=[startNetwork,canvas](bool wanted){canvas->setProperty("pgn_network_desired_on",wanted);canvas->setProperty("pgn_worker_reconnect_count",canvas->property("pgn_worker_reconnect_count").toInt()+1);startNetwork();};
   connectionRecovery->onWaiting=[canvas,testnetSummary,ticketProgressRail](int delay){canvas->setProperty("pgn_worker_reconnect_delay_ms",delay);testnetSummary->setText("Reconnecting · saved ticket retained");auto frame=canvas->property("pgn_network_ticket_frame").toJsonObject();frame.insert("phase","Reconnecting");frame.insert("source_stale",true);frame=pgn::ui::currentAssignmentPresentation(frame);canvas->setProperty("pgn_network_ticket_frame",frame);ticketProgressRail->present(frame);};
   connectionRecovery->awaitingStop=[networkMode,stopRequested]{return *networkMode&&*stopRequested;};
   connectionRecovery->onSilent=[canvas,device,deviceName=profile.value("device_name").toString(),stopRequested]{
    const auto label=QString("%1 (%2)").arg(deviceName.isEmpty()?QString("GPU"):deviceName,device.right(8));
    // Diagnostics keeps this wait; the ticket rail already shows the phase.
    auto notices=canvas->property("pgn_gpu_live_data_notices").toJsonObject();
    notices.insert(device,QString("%1 · %2").arg(label,*stopRequested?
      QString("Stopping · waiting for controller confirmation"):QString("Waiting for live miner data")));
    canvas->setProperty("pgn_gpu_live_data_notices",notices);
   };
   connectionRecovery->onSilenceCleared=[canvas=QPointer<QWidget>(canvas),device]{
    if(!canvas)return;
    auto notices=canvas->property("pgn_gpu_live_data_notices").toJsonObject();
    notices.remove(device);
    canvas->setProperty("pgn_gpu_live_data_notices",notices);
   };
   connectionRecovery->disconnected=[canvas,profile,miningToggle,pendingCard,ticketProgressRail,connectionRecovery,presentationSequence]{
    canvas->setProperty("pgn_worker_stream_phase","Disconnected");auto frame=canvas->property("pgn_network_ticket_frame").toJsonObject();frame.insert("phase","Disconnected");frame.insert("source_stale",true);const auto retainedRun=frame.value("ticket_id").toString();frame=pgn::ui::currentAssignmentPresentation(frame);canvas->setProperty("pgn_network_ticket_frame",frame);ticketProgressRail->present(frame);
    FrontierTelemetrySnapshot stale;stale.sequence=++*presentationSequence;stale.observedUtc=QDateTime::currentDateTimeUtc();stale.sourceMode="live";stale.runId=retainedRun;stale.authoritative=true;stale.stale=true;stale.gpuUuid=profile.value("gpu_uuid").toString();stale.gpuName=profile.value("device_name").toString();stale.state="stopped";stale.raw.insert("pgn_device_enabled",false);stale.raw.insert("pgn_process_running",false);pgn::ui::presentDevice(canvas,stale);
    const QSignalBlocker blocked(miningToggle);miningToggle->setChecked(false);miningToggle->setEnabled(true);if(connectionRecovery->needsAttention()&&!pendingCard->isEmpty()){pgn::ui::resolveDeviceControl(canvas,pendingCard->at(0),pendingCard->at(1),false,"Control connection could not restart; checkpoint retained");pendingCard->clear();}
   };
   const QPointer<QWidget> gpuCanvas(canvas);const QPointer<QPushButton> gpuToggle(miningToggle);
   const auto controlState=[gpuCanvas,gpuToggle]{
    if(!gpuCanvas||!gpuToggle)return QString("unavailable");
    const auto phase=gpuCanvas->property("pgn_network_ticket_frame").toJsonObject().value("phase").toString();
    if(phase=="Paused"&&!gpuToggle->isChecked())return QString("off");
    if(phase=="Starting"||phase=="Stopping"||!gpuToggle->isEnabled())return QString("pending");
    if(phase=="Searching"||phase=="Report ready")return gpuToggle->isChecked()?QString("on"):QString("pending");
    return QString("unavailable");
   };
   const auto waitForGpu=[&window,gpuCanvas,controlState](bool wanted,const QString& lease,bool releaseOnFailure,std::function<void(QString)> done){
    auto* timer=new QTimer(&window);timer->setInterval(100);auto elapsed=std::make_shared<QElapsedTimer>();elapsed->start();
    QObject::connect(timer,&QTimer::timeout,timer,[timer,elapsed,gpuCanvas,controlState,wanted,lease,releaseOnFailure,done=std::move(done)]{
     const auto state=controlState();const bool reached=state==(wanted?QString("on"):QString("off"));
     if(!reached&&elapsed->elapsed()<45000)return;
     timer->stop();timer->deleteLater();
     if(!reached&&releaseOnFailure&&gpuCanvas&&gpuCanvas->property("pgn_vanity_gpu_lease").toString()==lease)gpuCanvas->setProperty("pgn_vanity_gpu_lease",QVariant{});
     done(reached?QString{}:QString("GPU transition was not confirmed; review the mining card before retrying"));
    });timer->start();
   };
   pgn::ui::VanityGpuServices vanityGpu;vanityGpu.device=device;vanityGpu.label=profile.value("device_name").toString("Selected GPU");vanityGpu.host=profile.value("local").toBool()?"local":"remote";
   vanityGpu.sshProgram=profile.value("program").toString();vanityGpu.remoteEndpoint=profile.value("hardware_endpoint").toObject();
   vanityGpu.state=controlState;
   vanityGpu.pause=[canvas,miningToggle,waitForGpu,controlState](const QString& lease,std::function<void(QString)> done){
    const auto held=canvas->property("pgn_vanity_gpu_lease").toString(),state=controlState();
    if(!held.isEmpty()||state!="on"&&state!="off"){done("GPU control is busy; no vanity worker started");return;}
    canvas->setProperty("pgn_vanity_gpu_lease",lease);
    if(state=="off"){done({});return;}
    canvas->setProperty("pgn_network_desired_on",false);miningToggle->setChecked(false);waitForGpu(false,lease,true,std::move(done));
   };
   vanityGpu.release=[&window,canvas,miningToggle,waitForGpu](const QString& lease,bool resume,std::function<void(QString)> done){
    if(canvas->property("pgn_vanity_gpu_lease").toString()!=lease){done("GPU reservation changed; automatic mining resume withheld");return;}
    canvas->setProperty("pgn_vanity_gpu_lease",QVariant{});
    if(!resume||window.property("pgn_closing").toBool()){done({});return;}
    canvas->setProperty("pgn_network_desired_on",true);miningToggle->setEnabled(true);miningToggle->setChecked(true);waitForGpu(true,lease,false,std::move(done));
   };
   pgn::ui::bindVanityGpu(inspectWallet,vanityGpu);
   auto* closeAttempt=new pgn::ui::MiningWorkerCloseAttempt(&window,stream);
   closeAttempt->onReady=closeOwned;
   closeAttempt->onWaiting=[pendingNetwork,testnetSummary,ticketProgressRail,canvas]{
    *pendingNetwork=false;testnetSummary->setText("Closing · saving checkpoint and releasing GPU");auto frame=canvas->property("pgn_network_ticket_frame").toJsonObject();frame.insert("phase","Stopping");ticketProgressRail->present(frame);
   };
   closeAttempt->onFailure=[pendingNetwork,stopRequested,connectionRecovery,canvas,miningToggle,testnetSummary,ticketProgressRail](const QString& error){
    *pendingNetwork=false;*stopRequested=false;connectionRecovery->intent(false);canvas->setProperty("pgn_network_desired_on",false);
    const QSignalBlocker blocked(miningToggle);miningToggle->setChecked(false);miningToggle->setEnabled(true);miningToggle->setText("Start mining");testnetSummary->setText(error);
    auto frame=canvas->property("pgn_network_ticket_frame").toJsonObject();frame.insert("phase","Needs attention");frame.insert("source_stale",true);frame=pgn::ui::currentAssignmentPresentation(frame);canvas->setProperty("pgn_network_ticket_frame",frame);ticketProgressRail->present(frame);
   };
   new pgn::ui::MiningWorkerCloseGuard(&window,[closeAttempt,networkMode,inspectWallet,&window]{
    window.setProperty("pgn_closing",true);if(pgn::ui::drainVanityForClose(inspectWallet,[&window]{window.close();}))return false;
    return closeAttempt->requestClose(*networkMode);
   });
   QObject::connect(stream,&QProcess::started,&window,[stream,networkMode,stopRequested,canvas]{canvas->setProperty("pgn_worker_stream_error",QVariant{});if(*networkMode&&*stopRequested)stream->write("{\"action\":\"pause\"}\n");});
   processDiagnostics->launching("observer");stream->start();hardwareNotice->setText(profile.value("local").toBool()?"LOCAL · OPTIMIZED ENGINE":"REMOTE · OWNED OPTIMIZED ENGINE");status->setText("TESTNET · live worker presentation · Core verifies network state");
  };
   cpuFleet->onNormalFrame=[canvas,ticketProgressRail](QJsonObject frame){
   canvas->setProperty("pgn_cpu_normal_frame",frame);
   if(frame.value("schema")!="PGN_HORIZON_MINING_VIEW_V1"||!frame.value("source_device").toString().startsWith("CPU/"))return;
   ticketProgressRail->present(frame);
  };
  const auto cpuBundle=QCoreApplication::applicationDirPath()+"/EngineRuntime";
  const auto cpuHost=cpuBundle+"/network/horizon-engine-host"
#ifdef _WIN32
   ".exe"
#endif
   ;
  auto* cpuPrepareTimer=new QTimer(&window);cpuPrepareTimer->setInterval(3000);auto cpuPreparing=std::make_shared<bool>(false);
  const auto prepareCpu=[cpuPreparing,cpuPrepareTimer,cpuHost,cpuBundle,root,inspectWallet,cpuFleet,canvas,&window]{
   if(*cpuPreparing||!QFileInfo::exists(cpuHost))return;*cpuPreparing=true;
   pgn::ui::readWalletLocalConnection(inspectWallet,[cpuPreparing,cpuPrepareTimer,cpuHost,cpuBundle,root,cpuFleet,canvas,&window](QJsonObject context,QString error){
    if(!error.isEmpty()){*cpuPreparing=false;canvas->setProperty("pgn_cpu_normal_preparation",error);return;}
    const auto stateRoot=pgn::wallet::normalEngineStateDirectory(root,context.value("genesis").toString());
    if(stateRoot.isEmpty()){*cpuPreparing=false;canvas->setProperty("pgn_cpu_normal_preparation","Verified network identity is required");return;}
    pgn::engine::localRuntimeQuery(&window,cpuHost,{"--prepare-local-cpu","--bundle",cpuBundle,"--state-root",stateRoot},context,
     [cpuPreparing,cpuPrepareTimer,cpuFleet,canvas](QJsonObject value,QString error){
      *cpuPreparing=false;
      if(!error.isEmpty()||value.value("schema")!="PGN_LOCAL_RUNTIME_PROFILES_V1"||value.value("mining_started")!=false||value.value("allocation_requested")!=false||!cpuFleet->configureNormalMiner(value.value("cpu_profile").toObject())){canvas->setProperty("pgn_cpu_normal_preparation",error.isEmpty()?QString("CPU normal profile not ready"):error);return;}
      canvas->setProperty("pgn_cpu_normal_preparation","Ready; waiting for CPU ON");cpuPrepareTimer->stop();
     });
   });
  };
  QObject::connect(cpuPrepareTimer,&QTimer::timeout,&window,prepareCpu);cpuPrepareTimer->start();QTimer::singleShot(0,&window,prepareCpu);
  QFile streamProfile(pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime/worker-stream.json");
  if(streamProfile.open(QIODevice::ReadOnly)&&streamProfile.size()<=32768){
   const auto profile=QJsonDocument::fromJson(streamProfile.readAll()).object();streamProfile.close();attachWorker(profile,miningToggle);
  }else{
   testnetSummary->setText("Complete wallet setup to prepare local mining and auditing");
   pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"waiting_wallet","Complete wallet setup to enable mining");
   const auto bundle=QCoreApplication::applicationDirPath()+"/EngineRuntime";
   const auto host=bundle+"/network/horizon-engine-host"
#ifdef _WIN32
    ".exe"
#endif
    ;
   auto* prepareTimer=new QTimer(&window);prepareTimer->setInterval(3000);auto preparing=std::make_shared<bool>(false);
   const auto prepareLocal=[preparing,prepareTimer,host,bundle,root,inspectWallet,canvas,ticketProgressRail,testnetSummary,miningToggle,attachWorker,attachAuditIdentity,&window]{
    if(*preparing)return;
    if(!QFileInfo::exists(host)){pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"host_missing","The mining controller is missing from the extracted application folder");return;}
    *preparing=true;
    pgn::ui::readWalletLocalConnection(inspectWallet,[preparing,prepareTimer,host,bundle,root,canvas,ticketProgressRail,testnetSummary,miningToggle,attachWorker,attachAuditIdentity,&window](QJsonObject context,QString error){
     if(!error.isEmpty()){*preparing=false;pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"wallet_unavailable",error);return;}
     const auto stateRoot=pgn::wallet::normalEngineStateDirectory(root,context.value("genesis").toString());
     if(stateRoot.isEmpty()){*preparing=false;pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"identity_unverified","Verified network identity is required");return;}
     pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"preparing","Checking the local mining controller and GPU files");
     pgn::engine::localRuntimeQuery(&window,host,{"--prepare-local","--bundle",bundle,"--state-root",stateRoot},context,
      [preparing,prepareTimer,canvas,ticketProgressRail,testnetSummary,miningToggle,attachWorker,attachAuditIdentity,&window](QJsonObject value,QString error){
       *preparing=false;
       if(!error.isEmpty()||value.value("schema")!="PGN_LOCAL_RUNTIME_PROFILES_V1"||value.value("mining_started")!=false||value.value("allocation_requested")!=false||!value.value("profiles").isArray()||value.value("profiles").toArray().size()>32){pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"prepare_failed",error.isEmpty()?QString("Local preparation was refused"):error);return;}
       attachAuditIdentity(value.value("audit_identity").toObject());
       int index=0;for(const auto& item:value.value("profiles").toArray()){
        auto* toggle=index++?new QPushButton(&window):miningToggle;toggle->setCheckable(true);toggle->hide();attachWorker(item.toObject(),toggle);
       }
       canvas->setProperty("pgn_local_runtime_unsupported",value.value("unsupported"));
       if(canvas->property("pgn_local_gpu_profiles").toInt()>0){prepareTimer->stop();pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"ready","Prepared; computation waits for user ON");}
       else{prepareTimer->setInterval(15000);const auto hardware=value.value("hardware").toObject();const auto unsupported=value.value("unsupported").toArray();const auto reason=!unsupported.isEmpty()?unsupported.first().toObject().value("reason").toString():hardware.value("reason").toString();pgn::ui::presentMiningStartup(canvas,ticketProgressRail,"gpu_unavailable",reason.isEmpty()?QString("No compatible local GPU worker is available; retrying automatically"):reason);}
      });
    });
   };
   QObject::connect(prepareTimer,&QTimer::timeout,&window,prepareLocal);prepareTimer->start();QTimer::singleShot(0,&window,prepareLocal);
   auto* hardwareTimer=new QTimer(&window);hardwareTimer->setObjectName("pgn-card-reading");hardwareTimer->setInterval(5000);auto readingHardware=std::make_shared<bool>(false);
   const auto readHardware=[host,readingHardware,canvas,pgn,benchmark,hardwareNotice,&window]{
    if(*readingHardware||!QFileInfo::exists(host))return;*readingHardware=true;
    pgn::engine::localRuntimeReading(&window,host,{"--hardware"},[readingHardware,canvas,pgn,benchmark,hardwareNotice](QJsonObject value,QString error){
     *readingHardware=false;const auto sample=pgn::engine::localHardwareSnapshot(value);
     if(sample){pgn::ui::presentResources(canvas,*sample);pgn::ui::presentBenchmarkResources(benchmark,*sample);pgn->present(pgn::ui::miningCardStates(canvas));}
     hardwareNotice->setText(sample?"LOCAL · GPU TELEMETRY CONNECTED":"LOCAL · GPU TELEMETRY UNAVAILABLE");hardwareNotice->setToolTip(error.isEmpty()?value.value("reason").toString():error);
    });
   };
   QObject::connect(hardwareTimer,&QTimer::timeout,&window,readHardware);hardwareTimer->start();QTimer::singleShot(0,&window,readHardware);
  }

 }
 // Binding requests the catalogue immediately, so do it after attachment.
 pgn::ui::bindEngineModuleActions(engineConfiguration,[&bridge](const QJsonObject& command){bridge.moduleAction(command);});
 // A normal close ends the user's mining request, as a Stop does: the next launch
 // stays stopped. An update or a mode change keeps it (their restart resumes the
 // same choices), and so does the end of the Windows session; a crash, a power cut or a killed process never reaches this point.
 new pgn::ui::MiningCloseRequestWatch(&window,[&window,&captureMiningUpdate,installedGenesis,roleTransition,data=pgn::app::mutableDataRoot(root)]{
  {QSettings settings;pgn::app::rememberMiningAtClose(settings,QFileInfo::exists(pgn::update::miningRequestedPath(data)));}
  // Alex 20 Dec 2026 (Robert): "every opening" on, a normal close keeps the devices mining now (none: nothing kept).
  if(!window.property("pgn_update_shutdown").toBool()){
   try{const bool keep=QSettings().value(pgn::app::first_run_key::mineAtEveryOpening,false).toBool()&&
                       QFileInfo::exists(pgn::update::miningRequestedPath(data))&&captureMiningUpdate;
       pgn::app::saveMiningAtOpening(data,installedGenesis,keep?captureMiningUpdate():QJsonArray{});}
   catch(const std::exception& error){
    pgn::diagnostics::recordEvent("mining_opening_state_error",{{"error",QString::fromUtf8(error.what())}});}
  }
  try{pgn::update::miningCloseRequested(data,window.property("pgn_update_shutdown").toBool()||
        window.property("pgn_session_ending").toBool()||pgn::app::windowsSessionEnding(),
       roleTransition->pending(window.property("pgn_worker_close_epoch").toULongLong()));}
  catch(const std::exception& error){
   pgn::diagnostics::recordEvent("mining_request_marker_error",{{"by","closing Horizon"},{"error",QString::fromUtf8(error.what())}});
  }
 });
 QObject::connect(&app,&QCoreApplication::aboutToQuit,&window,[canvas,status]{
  // A bounded pre-exit receipt; process exit must be observed separately.
  QJsonObject receipt{{"type","pgn_application_about_to_quit"},{"pid",QCoreApplication::applicationPid()},
      {"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
      {"native_started",canvas->property("pgn_native_runtime_started").toBool()},
      {"close_ready",canvas->property("pgn_application_close_ready").toBool()},
      {"status",status->text().left(600)}};
  if(QCoreApplication::arguments().contains("--native-timing-audit")){
   for(const auto* name:{"pgn_native_timing_events","pgn_native_timing_bytes","pgn_native_timing_dropped"})
    receipt.insert(QString::fromLatin1(name),QJsonValue::fromVariant(canvas->property(name)));
  }
  QFile out;if(out.open(stdout,QIODevice::WriteOnly))out.write(QJsonDocument(receipt).toJson(QJsonDocument::Compact)+"\n");
 });
 // Native history is admitted in one publication batch and painted through
 pgn::ui::bindVerificationReceipts(canvas,pgn::app::mutableDataRoot(root)+"/runtime/independent-gap-verifications.sqlite",
     pgn::verification::localArchiveValidatorPins());
 // the cached dense layer. The conserved prototype archive remains paginated
 // until its complete bounded-memory projection is connected.
 // A new read-only viewer can be qualified without covering the operator's
 // foreground application; no input or visibility mutation of other windows.
 const bool startHidden=QCoreApplication::arguments().contains("--start-hidden");
#ifdef Q_OS_WIN
 pgn::diagnostics::recordEvent("open_again_after_windows_restart",
     {{"asked",pgn::app::openAgainAfterWindowsRestart(QCoreApplication::arguments())}});
#endif
 if(!startHidden){
 #ifdef PGN_UI_START_MINIMIZED
 if(testnetMode)window.show();else window.showMinimized();
 #else
 if(QCoreApplication::arguments().contains("--start-minimized"))window.showMinimized();
 else window.show();
 #endif
 }
#ifdef Q_OS_WIN
 // The health-check launch can precede the selector commit. Inspect the
 // selector asynchronously and leave the installation helper free to exit.
 const QFileInfo runningCohort(applicationDirectory);
 if(!updateState.isEmpty()&&QRegularExpression("^[0-9a-f]{20}$").match(runningCohort.fileName()).hasMatch()
    &&runningCohort.absolutePath().compare(QDir::cleanPath(updateState+"/installation/cohorts"),Qt::CaseInsensitive)==0){
  struct RetirementRequest {
   pgn::update::ComponentUpdateDeployment deployment;
   QJsonObject request;
   bool waiting{};
  };
  struct RetirementBudget {
   int commitChecks{10};
   int attempts{3};
  };
  auto* retry=new QTimer(&window);
  retry->setSingleShot(true);
  const auto budget=std::make_shared<RetirementBudget>();
  const auto closing=[&window]{
   return window.property("pgn_closing").toBool()||window.property("pgn_update_shutdown").toBool();
  };
  // Starting the cleaning helper can hold the window for 15 s on a busy disk (Alex, 23 Dec 2026, 02:36): never in front of someone.
  const auto unattended=[&window]{
   LASTINPUTINFO last{sizeof(LASTINPUTINFO),0};
   return window.isMinimized()||!window.isVisible()||(GetLastInputInfo(&last)&&GetTickCount()-last.dwTime>=300000);
  };
  QObject::connect(retry,&QTimer::timeout,&window,[retry,closing,unattended,applicationDirectory,updateState,installedGenesis,testnetMode,
      mutableRoot=pgn::app::mutableDataRoot(root),budget]{
   if(closing()){retry->deleteLater();return;}
   if(!unattended()){retry->start(60000);return;}
   const auto again=[retry,closing](int remaining){
    if(remaining>0&&!closing())retry->start(45000);
    else retry->deleteLater();
   };
   auto* preparation=new QFutureWatcher<RetirementRequest>(retry);
   QObject::connect(preparation,&QFutureWatcher<RetirementRequest>::finished,retry,[retry,preparation,closing,again,budget]{
    auto prepared=preparation->result();
    preparation->deleteLater();
    if(closing()){retry->deleteLater();return;}
    if(prepared.waiting){again(--budget->commitChecks);return;}
    if(prepared.request.isEmpty()){retry->deleteLater();return;}
    const auto next=[again,budget]{again(--budget->attempts);};
    auto* service=new pgn::update::ComponentUpdateService(std::move(prepared.deployment),retry);
    service->onResult=[service,next,again,budget](const QJsonObject& result){
     service->deleteLater();
     if(result.value("writer_busy").toBool())again(--budget->commitChecks);
     else next();
    };
    service->onError=[service,retry,next](const QString& error){
     service->deleteLater();
     if(error.contains("Unknown update operation"))retry->deleteLater();
     else next();
    };
    if(!service->start(prepared.request)){service->deleteLater();next();}
   });
   preparation->setFuture(QtConcurrent::run([applicationDirectory,updateState,installedGenesis,testnetMode,mutableRoot]()->RetirementRequest{
    const QString store=updateState+"/installation";
    const QFileInfo selector(store+"/current.json");
    QFile file(selector.filePath());
    if(!selector.isFile()||selector.isSymLink()||selector.isJunction())return {};
    if(!file.open(QIODevice::ReadOnly))return {{},{},true};
    if(file.size()>128*1024)return {};
    const auto selected=QJsonDocument::fromJson(file.read(128*1024+1)).object();
    if(selected.value("schema")!="PGN_ACTIVE_COHORT_V1"||selected.value("genesis_hash")!=installedGenesis)return {};
    const auto current=QFileInfo(applicationDirectory).canonicalFilePath();
    if(current.isEmpty()||QFileInfo(selected.value("cohort").toString()).canonicalFilePath()!=current)return {{},{},true};
    const auto previous=QFileInfo(selected.value("previous").toObject().value("cohort").toString()).canonicalFilePath();
    const QRegularExpression cohortName("^[0-9a-f]{20}$");
    bool pending=!QDir(store+"/retirements").entryList({"*.json","*.pending"},QDir::Files|QDir::Hidden).isEmpty();
    if(!pending)for(const auto& candidate:QDir(store+"/cohorts").entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot)){
     if(!cohortName.match(candidate.fileName()).hasMatch())continue;
     const auto path=candidate.canonicalFilePath();
     if(!path.isEmpty()&&path!=previous&&path!=current){pending=true;break;}
    }
    if(!pending)return {};
    try{
     auto deployment=pgn::update::componentUpdateDeployment(applicationDirectory,testnetMode);
     if(deployment.context.value("genesis_hash")!=installedGenesis)return {};
     auto request=pgn::update::componentUpdateRequest(deployment,{},applicationDirectory,mutableRoot,"retire_installations",{"ui"});
     return {std::move(deployment),std::move(request)};
    }catch(const std::exception&){return {};}
   }));
  });
  // Well after the opening (Alex, 23 Dec 2026): 25 s after it, this cleaning read the disk for seven minutes while the node,
  // its service and every tab were loading, on each computer that had just updated.
  retry->start(600000);
 }
#endif
 // Fit after Qt has resolved every page's minimum and the native title frame.
 // Initial resize alone can be silently enlarged by a hidden tab's layout.
 QTimer::singleShot(0,&window,[&window,miningPage]{if(const auto* screen=window.screen()){
  const auto available=screen->availableGeometry();const auto frame=window.frameGeometry().size()-window.size();
  // The ignored hidden-page hints must not let a user compress Mining below
  // its measured readable section height. Never impose a minimum taller than
  // the actual work area; very small displays remain separately unqualified.
  window.setMinimumHeight(pgn::ui::MiningLayout::minimumWindowHeight(
       window.height()-miningPage->height(),available.height()-frame.height()-16));
  window.resize(qMin(1380,available.width()-frame.width()-16),qMin(970,available.height()-frame.height()-16));
  window.move(available.center()-QPoint(window.frameGeometry().width()/2,window.frameGeometry().height()/2));
 }});
  new pgn::ui::WindowScreenFit(window,[&window,miningPage]{return window.height()-miningPage->height();});
  const bool showCommunity=argc>4&&QString::fromLocal8Bit(argv[4])=="--show-community";
  if(showCommunity){major->setCurrentIndex(0);tabs->setCurrentWidget(community);}
 const bool showWallet=argc>4&&QString::fromLocal8Bit(argv[4])=="--show-wallet";
 if(showWallet||inspectWallet->property("pgn_wallet_setup_required").toBool()){major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();}
  else if(!showCommunity&&!firstRunWindow)major->setCurrentIndex(homeIndex);
 // Optional QA capture uses the actual visible window, never a mock model.
 if(argc>3&&!QString::fromLocal8Bit(argv[3]).startsWith("--")){const QString capture=QString::fromLocal8Bit(argv[3]);
  QTimer::singleShot(20000,&window,[&window,canvas,community,capture]{
   window.grab().save(capture);
   const QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},
    {"captured_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
    {"archive_pairs",canvas->property("pgn_archive_pairs").toLongLong()},
    {"time_history_points",canvas->property("pgn_catalog_time_points").toLongLong()},
    {"current_run_points",canvas->property("pgn_catalog_current_time_points").toLongLong()},
    {"graph_inputs_paused",canvas->property("pgn_graph_inputs_paused").toBool()},
    {"window_width",window.width()},{"window_height",window.height()},
    {"window_frame_fits_available_screen",window.screen()&&window.screen()->availableGeometry().contains(window.frameGeometry())},
    {"community_width",community->width()},{"community_height",community->height()},
    {"community_minimum_height",community->minimumSizeHint().height()}};
   QSaveFile file(capture+".json");if(file.open(QIODevice::WriteOnly)){
    file.write(QJsonDocument(receipt).toJson());file.commit();}
  });}
 if(showWallet||(argc>4&&QString::fromLocal8Bit(argv[4])=="--show-community")){
  const QString capture=QString::fromLocal8Bit(argv[3]);
  QTimer::singleShot(21000,&window,[&window,tabs,canvas,community,major,pgn,walletButton,toolsButton,showWallet,capture]{major->setCurrentIndex(0);pgn->setChecked(true);toolsButton->show();tabs->setCurrentWidget(canvas);auto* ready=new QTimer(&window);ready->setInterval(50);
   QObject::connect(ready,&QTimer::timeout,&window,[&window,tabs,canvas,community,major,pgn,walletButton,toolsButton,showWallet,capture,ready,attempt=0]() mutable {
    const bool complete=!canvas->property("pgn_native_loading").toBool()&&
      (canvas->property("pgn_catalog_time_points").toLongLong()==0||canvas->property("pgn_native_visible_points").toLongLong()>0);
    if(!complete&&++attempt<200)return;
    window.grab().save(capture+".mining.png");
    const QJsonObject receipt{{"gui_pid",QCoreApplication::applicationPid()},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
     {"complete_raster",complete},{"visible_points",canvas->property("pgn_native_visible_points").toLongLong()},
     {"archive_time_points",canvas->property("pgn_catalog_time_points").toLongLong()},
     {"render_ns",canvas->property("pgn_native_render_ns").toLongLong()},
     {"cache_bytes",canvas->property("pgn_native_cache_bytes").toLongLong()},
     {"cache_frames",canvas->property("pgn_native_cache_frames").toLongLong()},
     {"cache_hits",canvas->property("pgn_native_cache_hits").toLongLong()}};
    QSaveFile file(capture+".mining.json");if(file.open(QIODevice::WriteOnly)){file.write(QJsonDocument(receipt).toJson());file.commit();}
    ready->stop();ready->deleteLater();if(showWallet){major->setCurrentIndex(1);walletButton->setChecked(true);toolsButton->show();}else{pgn->setChecked(true);tabs->setCurrentWidget(community);}
   });ready->start();});
 }
 // Only after the assistant of a first start: the same steps, now followed for real (model 47A).
 if(firstRunWindow)new pgn::ui::FirstStartCard(major,useLocalCore,[&window,canvas,inspectWallet,useLocalCore]{return pgn::ui::readFirstStart(&window,canvas,inspectWallet,useLocalCore,QSettings());});
 markStartup(5,"Opening the main window");
 QTimer::singleShot(0,&window,[&startupWindow,&markStartup,&window,&flightRecorder,&startupHistory,auditAnimation,networkWork,home,homeFeed]{
  markStartup(6,"Interface ready");
  flightRecorder.startup(startupHistory);
  // Home is the first page: the loading screen leaves once it shows its figures.
  homeFeed->warming=true;homeFeed->readLedger();
  home->warm([&startupWindow,&window,homeFeed,auditAnimation,networkWork]{
   homeFeed->warming=false;
   // The waterline of the launch becomes the edge under the navigation (mockup C).
   const auto* navigation=window.findChild<QWidget*>("horizonCoinNavigation");
   startupWindow.finish(navigation&&navigation->isVisible()&&!window.isMinimized()?
    QRect(navigation->mapToGlobal(QPoint(0,navigation->height()-1)),QSize(navigation->width(),1)):QRect{});
   // Keep the optional map and renderer off the interface startup path.
   QTimer::singleShot(0,&window,[auditAnimation,networkWork]{
    if(networkWork)networkWork->prepareStartupMap();
    if(auditAnimation)auditAnimation->prepareForStartup([]{});
   });
  });
 });
 // After a failed update the updater puts the previous version back and starts it
 // again. Say so once, without blocking, so the user knows why nothing changed.
 QTimer::singleShot(2000,&window,[&window,updateState,installedGenesis]{
  const auto print=pgn::update::componentUpdateRollbackFingerprint(installedGenesis).toLatin1();
  if(print.isEmpty()||updateState.isEmpty())return;
  QFile shown(updateState+"/rollback-notice");
  if(shown.open(QIODevice::ReadOnly)&&shown.read(64)==print)return;
  shown.close();
  QSaveFile mark(updateState+"/rollback-notice");
  if(mark.open(QIODevice::WriteOnly)){mark.write(print);mark.commit();}
  auto* box=new QMessageBox(QMessageBox::Information,QStringLiteral("Update not installed"),
   QStringLiteral("The last update could not finish, so Horizon put the previous version back.\n"
                  "Your wallet, chain data and mining were kept.\n\n"
                  "You can try again with the Updates button at the bottom of the window."),QMessageBox::Ok,&window);
  box->setObjectName("pgn-update-rollback-notice");box->setAttribute(Qt::WA_DeleteOnClose);box->setModal(false);box->show();
 });
 // After the updater: its health check is the launch that stays open. Once the update is kept, this version is
 // noted as seen and no assistant comes (Alex, 18 Dec 2026: only a release freshly downloaded brings it).
 // Nothing else changes: mining resumes as after any update.
 if(updateHealthcheck&&launch.installedByUpdater){
  auto* kept=new QTimer(&window);
  QObject::connect(kept,&QTimer::timeout,&window,[kept,launch=pgn::app::firstRunAfterUpdate(launch),store=updateState+"/installation",applicationDirectory,installedGenesis]{
   if(!pgn::app::updateKept(store,installedGenesis,applicationDirectory))return;
   kept->stop();
   QSettings settings;
   pgn::app::beginFirstRun(settings,launch);
  });
  kept->start(2000);
 }
 return exitGuard.status(app.exec());
}

int main(int argc,char** argv) {
#ifdef Q_OS_LINUX
 // The watchdog started by bindChildrenToHorizon (no Qt, no window).
 if(argc==4&&std::string_view(argv[1])=="--horizon-watchdog")
  return pgn::app::runHorizonWatchdog(QByteArray(argv[2]),pid_t(std::atoll(argv[3])));
#endif
 pgn::app::endCrashedProgramsAtOnce();
 std::optional<HorizonRestart> restart;
 const int status=runHorizon(argc,argv,restart);
 // runHorizon has released the UI scope lease, window and all owned resources.
 pgn::app::ExitGuard::released();
 if(!openHorizonAgain(status,restart)){
  std::cerr<<"Could not restart Horizon. Open Horizon again to use the selected startup mode.\n";
  return 9;
 }
 return status;
}
