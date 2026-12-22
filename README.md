# filewatch

ابزار خط فرمان لینوکس برای لاگ‌گیری از رویدادهای فایل‌سیستم (ساخت، حذف، آپدیت، تغییر نام) با استفاده از `inotify` کرنل. برای اجرا به دسترسی root نیاز دارد.

## ساخت

```bash
g++ -O2 -std=c++17 -o filewatch filewatch.cpp
```

## اجرا

```bash
sudo ./filewatch /home /etc /var
```

با `Ctrl+C` متوقف می‌شود.

## گزینه‌ها

| گزینه | توضیح |
| --- | --- |
| `-o <file>` | مسیر فایل خروجی لاگ (پیش‌فرض: `./filewatch.log`) |
| `-ex <path>` | مسیری که نباید بررسی شود. قابل تکرار، با کاما جدا شده یا شامل wildcard (`*`, `?`, `[]`) |
| `-h`, `--help` | نمایش راهنما |

### مثال‌ها

```bash
# خروجی در مسیر دلخواه
sudo ./filewatch -o /var/log/filewatch.log /home

# حذف چند مسیر از بررسی (تکرار -ex)
sudo ./filewatch -ex /home/mr_omid/projects -ex /home/mr_omid/.cache /home

# حذف چند مسیر با کاما
sudo ./filewatch -ex /home/a,/home/b -o out.log /home

# حذف با wildcard
sudo ./filewatch -ex "/home/*/.cache" -ex "/var/log/*" /
```

## نمونه خروجی

```
[2026-12-22 14:05:11] /home/test created
[2026-12-22 14:05:12] /home/test updated
[2026-12-22 14:05:30] /home/test deleted
```

انواع رویداد: `created`, `deleted`, `updated`, `updated (attributes changed)`, `moved out / renamed from`, `moved in / renamed to` و برای پوشه‌ها همراه با برچسب `(directory)`.

## نکته‌ها

- فایل لاگ خود برنامه به‌طور خودکار نادیده گرفته می‌شود تا حلقه بی‌پایان ایجاد نشود.
- لاگ در صورت رسیدن به ۱۰۰ مگابایت به `<log>.1` منتقل می‌شود.
- اگر خطای `No space left on device` دیدید (محدودیت watch کرنل):
  ```bash
  sysctl fs.inotify.max_user_watches=524288
  ```
- پوشه‌های جدید به‌صورت خودکار به رصد اضافه می‌شوند (به‌جز مسیرهای `-ex`).
