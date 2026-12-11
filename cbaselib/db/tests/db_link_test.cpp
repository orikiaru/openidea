#include "oi_db.h"
#include <cstdio>

int main()
{
	const OI::Db::BoundSql stSql{"SELECT ?", {std::string(1, static_cast<char>(0xff))}};
	const auto sScript = stSql.ToMySqlScript();
	const std::string_view sExpected =
	    "SET @oi_sql = _utf8mb4'SELECT ?';\n"
	    "PREPARE oi_check FROM @oi_sql;\n"
	    "SET @oi_p0 = X'FF';\n"
	    "EXECUTE oi_check USING @oi_p0;\n"
	    "DEALLOCATE PREPARE oi_check;\n";
	if (sScript != sExpected)
	{
		std::fputs("unexpected script for the one-byte text parameter\n", stderr);
		return 1;
	}
	return 0;
}
