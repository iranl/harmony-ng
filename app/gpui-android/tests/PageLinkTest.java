package io.github.avias8.harmonyng.android;

/** No DNS lookups or network access. Run on a desktop JDK. */
public final class PageLinkTest {
    public static void main(String[] args) {
        int checked = 0;
        for (String value : new String[]{
            "https://github.com/avias8/harmony-ng", "https://github.com/iranl/harmony-ng/releases/tag/v4.0.3",
            "https://github.com/avias8/harmony-ng/releases", "https://www.avivarma.ca/harmony-ng-ios/#contact",
            "https://avias8.github.io/", "http://10.1.2.3:8089/", "https://172.16.0.8/",
            "http://192.168.254.254", "http://169.254.0.6:8089", "http://Living-Room.local.:8089/",
            "http://Harmony-Hub.local/", "http://[fd00::123]:8089/"}) {
            if (!PageLink.allowed(value)) throw new AssertionError(value);
            checked++;
        }
        for (String value : new String[]{
            null, "", "https:", "https:github.com", "https://", "http://github.com/avias8/harmony-ng",
            "intent://10.1.2.3", "file://home.local/", "javascript:alert(1)", "data:text/html,X",
            "https://github.com@10.1.2.3/", "https://10.2.0.1@github.com/", "https://github.com%2f@evil.invalid/",
            "https://github.com.evil.invalid/", "https://github.com/iranl/harmony-ng/../../unrelated",
            "https://github.com/iranl/harmony-ng.evil", "https://github.com/other/repo", "https://github.com:9/",
            "http://010.0.0.1/", "http://10.0.0.256/", "http://10.1/", "http://172.15.0.1/",
            "http://172.32.0.1/", "http://192.169.0.1/", "http://8.8.8.8/", "http://[::1]/",
            "http://10.2.0.1:8089/api/command", "http://10.2.0.1:08089/", "http://10.2.0.1:8089/?token=a",
            "http://10.2.0.1:8089/#secret", "http://10.2.0.1:22/", "http://a.local\\@evil.invalid",
            "http://host%2Elocal/", "https://github.com/avias8/harmony-ng/\n", "https://www.avivarma.ca/" + "a".repeat(2048)}) {
            if (PageLink.allowed(value)) throw new AssertionError(value);
            checked++;
        }
        System.out.println(checked + " external link checks passed");
    }
}
