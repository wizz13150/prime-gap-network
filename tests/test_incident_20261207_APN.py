"""APN. Profile edits, renamed settings, Light submission and a second Chat client."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, TESTS, build

PROBE = r'''
#include "ui/public_profile_button.h"
#include "social/social_display_resolver.h"
#include <QApplication>
#include <memory>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir root;
    need(root.isValid(), "isolated profile");
    QCoreApplication::setOrganizationName("initialisation-test");
    QCoreApplication::setApplicationName("APN");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, root.path());
    const QString label = "Mira_17";
    const auto consent = [] { return ui::confirmedSocialProfileName(QSettings()); };
    const auto observed = [] { return QSettings().value("public/networkProfileName").toString(); };
    Network n;
    // The test service forwards its *admitted* row to an independent Chat reader.
    // The upstream Light double omits the operator fields required by Chat.
    const social::Identity observer{n.genesis, "0014" + QString(40,'c')};
    int reads = 0;
    bool stale = false;
    social::NativeDisplayResolver reader([&](QString method, QJsonArray args, auto done) {
        need(method == "getsocialdisplaylinks" || method == "getblockhash", "read-only client");
        n.rpc(method, args, [&, method, done](QJsonValue value, QString error) {
            if (method == "getblockhash" && stale) value = QString(64, 'f');
            if (method == "getsocialdisplaylinks") {
                ++reads;
                auto result = value.toObject();
                auto row = result["results"].toArray().at(0).toObject();
                if (row["state"] == "linked") {
                    social::NameLinkPacket packet;
                    need(social::decodeNameLinkPacket(n.submitted, n.genesis, packet).isEmpty()
                         && QJsonValue(packet.id) == row.value("certificate_id"), "same certificate");
                    row["operator_id"] = packet.statement["operator_id"];
                    row["operator_script"] = n.wallet;
                }
                result["results"] = QJsonArray{row};
                value = result;
            }
            done(value, error);
        });
    }, observer);
    const auto read = [&] {
        social::Snapshot view;
        view.identity = observer;
        view.section = social::Section::Chat;
        view.entries.resize(1);
        view.entries[0].authorId = n.wallet;
        view.entries[0].author = "Miner";
        QString seen;
        const int before = reads;
        reader.decorate(view, [&](social::Snapshot page, QString error) {
            need(error.isEmpty() && page.entries.size() == 1, "chat response");
            seen = page.entries[0].author;
        });
        need(reads == before + 1 && !seen.isEmpty(), "independent lookup");
        return seen;
    };
    const auto localOnly = [&](auto* button) {
        need(ui::publicNameOnlySaved(QSettings()) && consent().isEmpty() && observed().isEmpty(),
             "stored draft remains local");
        need(button->text().endsWith(label + " (not published)")
             && button->accessibleName().contains("not published")
             && !button->property("pgn_public_name_network_confirmed").toBool(), "honest header");
    };
    {
        std::unique_ptr<QPushButton> button(ui::createPublicProfileButton(nullptr));
        auto* field = button->findChild<QLineEdit*>("pgn-public-profile-name");
        need(field != nullptr, "editable profile");
        field->clear();
        for (const auto c : label) field->insert(QString(c));
        emit field->editingFinished();
        localOnly(button.get());
        // Emulate the old key written on focus loss. It predates explicit consent.
        QSettings old;
        old.setValue("public/socialProfileName", label);
        old.sync();
        localOnly(button.get());
        auto writer = n.publisher(root.filePath("name.json"));
        writer->ensure(consent());
        spin(30);
        need(n.submits == 0 && n.signatures == 0 && read() == "Miner", "draft invisible on Chat");
        // Since 10 Dec, startup auto-publishes a first name unless explicitly declined.
        old.setValue("public/publishDeclined", true);
        old.sync();
        emit button->menu()->aboutToHide();
        localOnly(button.get());
    }
    std::unique_ptr<QPushButton> button(ui::createPublicProfileButton(nullptr));
    auto* field = button->findChild<QLineEdit*>("pgn-public-profile-name");
    need(field && field->text() == label, "legacy settings survived restart");
    localOnly(button.get());
    need(read() == "Miner", "declined on restart");
    emit field->returnPressed();
    need(consent() == label && observed().isEmpty() && read() == "Miner", "consent alone is local");
    n.dropSubmits = true;
    {
        auto writer = n.publisher(root.filePath("name.json"));
        writer->ensure(consent());
        spin(180);
        need(n.submits == 1 && n.signatures == 2 && n.state == "unlinked" && read() == "Miner",
             "dropped submission cannot reach the second client");
    }
    n.dropSubmits = false;
    auto writer = n.publisher(root.filePath("name.json"));
    writer->shown = [](QString shown) { QSettings save; ui::observePublicNameOnNetwork(save, shown); };
    writer->ensure(consent());
    spin(200);
    need(n.submits == 2 && n.state == "linked" && n.shown == label && n.anchoredOnActiveChain(),
         "admitted on the active branch after restart");
    stale = true;
    need(read() == "Miner", "a mismatched anchor proves nothing");
    stale = false;
    need(read().startsWith(label + " ") && observed() == label, "confirmed by both clients");
    std::cout << "APN OK draft legacy declined consent dropped stale linked" << std::endl;
}
'''


class PublicName(unittest.TestCase):
    def test_draft_migration_and_second_reader(self):
        fixture = (TESTS / "public_name_chain_reset_test.cpp").read_text(encoding="utf-8")
        network, marker, _ = fixture.partition("int main(")
        self.assertTrue(marker)
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "APN.cpp"
            source.write_text(network + PROBE, encoding="utf-8")
            diagnostics = ROOT / "src/diagnostics"
            exe, env = build(source, directory, includes=[TESTS],
                             extra=[diagnostics / "flight_recorder.cpp", diagnostics / "redaction.cpp"])
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True,
                                    timeout=60, text=True, errors="replace")
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("APN OK draft legacy declined consent dropped stale linked", result.stdout)


if __name__ == "__main__":
    unittest.main()
