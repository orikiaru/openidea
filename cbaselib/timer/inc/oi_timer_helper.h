#pragma once
#include <time.h>
#include <stdint.h>
#include <string>
#include <optional>
#include <sys/time.h>

namespace OI
{
namespace Timer
{
// 存盘用。ts 是当时的时间，offset_sec 是切点偏移。
// offset_sec 改成 86400 就是整段再偏一天，已存的 ts 不用改。
// 日切想改到 05:00，把 offset_sec 设成 -5*3600。
// CrossWeek 从本地周一零点切。CrossWeekday 把这道切线挪到指定的星期几，比如每周三刷新。
// 和 struct tm 的 tm_wday 同一个数：0 周日，1 周一，一直到 6 周六。
// For persistence, ts stores the original time and offset_sec shifts the boundary.
// Setting offset_sec to 86400 shifts the entire interval by one day without modifying stored ts values.
// Set offset_sec to -5*3600 for a daily boundary at 05:00.
// CrossWeek uses local midnight on Monday. CrossWeekday moves the boundary to a chosen weekday, for example Wednesday.
// Same numbering as struct tm::tm_wday, from Sunday (0) through Saturday (6).
enum Weekday
{
	WeekdaySunday = 0,
	WeekdayMonday = 1,
	WeekdayTuesday = 2,
	WeekdayWednesday = 3,
	WeekdayThursday = 4,
	WeekdayFriday = 5,
	WeekdaySaturday = 6
};

struct TimeMark
{
	time_t iTimestamp;
	int64_t iOffsetSeconds;
	TimeMark()
	    : iTimestamp(0), iOffsetSeconds(0)
	{
	}
};

struct DateTime
{
	int32_t iYear = 0;
	int32_t iMonth = 0;
	int32_t iDay = 0;
	int32_t iHour = 0;
	int32_t iMinute = 0;
	int32_t iSecond = 0;
};

// Unix 秒，默认 UTC。固定时差按分钟，东八区传 480。失败返回 std::nullopt。
// Unix seconds, UTC by default. Supply a fixed offset in minutes, such as 480 for UTC+8. Return std::nullopt on failure.
std::optional<int64_t> ToUnixSeconds(const DateTime& stDate, int32_t iUtcOffsetMinutes = 0);
std::optional<DateTime> FromUnixSeconds(int64_t iTimestamp, int32_t iUtcOffsetMinutes = 0);

// C++20 chrono 百分号格式，输出 UTC；解析时 %z 的数值时差计入时间戳。
// Use C++20 chrono percent formats. Format in UTC and apply the numeric %z offset when parsing.
std::optional<std::string> FormatUnixSeconds(int64_t iTimestamp, const std::string& sFormat = "%F %T");
std::optional<int64_t> ParseUnixSeconds(const std::string& sText, const std::string& sFormat = "%F %T");

time_t GetTime();
tm GetLocalTime();
timeval GetCurTickTime();

time_t Shift(time_t iTimestamp, int64_t iOffsetSeconds);
TimeMark Capture(int64_t iOffsetSeconds = 0);

int64_t DayPeriod(time_t iTimestamp, int64_t iOffsetSeconds = 0);
int64_t WeekPeriod(time_t iTimestamp, int64_t iOffsetSeconds = 0);
int64_t WeekdayPeriod(time_t iTimestamp, int iWeekday, int64_t iOffsetSeconds = 0);
int64_t MonthPeriod(time_t iTimestamp, int64_t iOffsetSeconds = 0);
int64_t YearPeriod(time_t iTimestamp, int64_t iOffsetSeconds = 0);

bool SameDay(time_t iFirst, time_t iSecond, int64_t iOffsetSeconds = 0);
bool SameWeek(time_t iFirst, time_t iSecond, int64_t iOffsetSeconds = 0);
bool SameWeekday(time_t iFirst, time_t iSecond, int iWeekday, int64_t iOffsetSeconds = 0);
bool SameMonth(time_t iFirst, time_t iSecond, int64_t iOffsetSeconds = 0);
bool SameYear(time_t iFirst, time_t iSecond, int64_t iOffsetSeconds = 0);

// now 落到了比 old 更晚的一格才算跨过。时间往回走不算。
// Count a crossing only when now falls in a later interval than old. Backward clock changes do not count.
bool CrossDay(time_t iOldTimestamp, time_t iNowTimestamp, int64_t iOffsetSeconds = 0);
bool CrossWeek(time_t iOldTimestamp, time_t iNowTimestamp, int64_t iOffsetSeconds = 0);
bool CrossWeekday(time_t iOldTimestamp, time_t iNowTimestamp, int iWeekday, int64_t iOffsetSeconds = 0);
bool CrossMonth(time_t iOldTimestamp, time_t iNowTimestamp, int64_t iOffsetSeconds = 0);
bool CrossYear(time_t iOldTimestamp, time_t iNowTimestamp, int64_t iOffsetSeconds = 0);

bool CrossDay(const TimeMark& stSaved, time_t iNowTimestamp);
bool CrossWeek(const TimeMark& stSaved, time_t iNowTimestamp);
bool CrossWeekday(const TimeMark& stSaved, time_t iNowTimestamp, int iWeekday);
bool CrossMonth(const TimeMark& stSaved, time_t iNowTimestamp);
bool CrossYear(const TimeMark& stSaved, time_t iNowTimestamp);
}
}
