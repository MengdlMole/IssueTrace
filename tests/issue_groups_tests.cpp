#include "issue_groups.hpp"

#include <QElapsedTimer>
#include <QTextStream>
#include <cassert>

int main() {
    std::vector<issuetrace::StoredIssue> issues(6);
    issues[0].groupName = "支付";
    issues[1].groupName = "支付/退款";
    issues[2].groupName = "支付/回调/网关";
    issues[3].groupName = "支付/回调";
    issues[4].groupName = "支付测试";
    const auto groups = buildIssueGroups(issues, R"(["支付测试","支付","支付/退款","支付/回调"])");
    const auto check = [&](int index, QString path, int depth, int count, bool children) {
        const auto row = groups.at(index).toMap();
        assert(row["path"] == path && row["depth"].toInt() == depth);
        assert(row["count"].toInt() == count && row["hasChildren"].toBool() == children);
    };
    assert(groups.size() == 7);
    check(0, "", 0, 6, false);
    check(1, "__default__", 0, 1, false);
    check(2, "支付测试", 0, 1, false);
    check(3, "支付", 0, 4, true);
    check(4, "支付/退款", 1, 1, false);
    check(5, "支付/回调", 1, 2, true);
    check(6, "支付/回调/网关", 2, 1, false);

    issues.resize(12000);
    for (std::size_t i = 0; i < issues.size(); ++i)
        issues[i].groupName = "service-" + std::to_string(i % 100) + "/module-" + std::to_string(i % 3000);
    QElapsedTimer timer;
    timer.start();
    const auto large = buildIssueGroups(issues, std::nullopt);
    QTextStream(stdout) << "12000 events, 3100 groups: " << timer.elapsed() << " ms\n";
    assert(large.size() == 3102);
    for (int i = 2; i < large.size(); ++i) {
        const auto row = large.at(i).toMap();
        assert(row["count"].toInt() == (row["depth"].toInt() ? 4 : 120));
    }
}
