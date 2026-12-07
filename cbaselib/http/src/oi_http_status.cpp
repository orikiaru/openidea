#include "oi_http_message.h"

namespace OI::Http
{
const char* Response::ReasonPhrase(int32_t iStatus) noexcept
{
	switch (iStatus)
	{
	case Status::HTTP_CONTINUE:
		return "Continue";
	case Status::HTTP_SWITCHING_PROTOCOLS:
		return "Switching Protocols";
	case Status::HTTP_PROCESSING:
		return "Processing";
	case Status::HTTP_EARLY_HINTS:
		return "Early Hints";
	case Status::HTTP_OK:
		return "OK";
	case Status::HTTP_CREATED:
		return "Created";
	case Status::HTTP_ACCEPTED:
		return "Accepted";
	case Status::HTTP_NON_AUTHORITATIVE_INFORMATION:
		return "Non-Authoritative Information";
	case Status::HTTP_NO_CONTENT:
		return "No Content";
	case Status::HTTP_RESET_CONTENT:
		return "Reset Content";
	case Status::HTTP_PARTIAL_CONTENT:
		return "Partial Content";
	case Status::HTTP_MULTI_STATUS:
		return "Multi-Status";
	case Status::HTTP_ALREADY_REPORTED:
		return "Already Reported";
	case Status::HTTP_IM_USED:
		return "IM Used";
	case Status::HTTP_MULTIPLE_CHOICES:
		return "Multiple Choices";
	case Status::HTTP_MOVED_PERMANENTLY:
		return "Moved Permanently";
	case Status::HTTP_FOUND:
		return "Found";
	case Status::HTTP_SEE_OTHER:
		return "See Other";
	case Status::HTTP_NOT_MODIFIED:
		return "Not Modified";
	case Status::HTTP_USE_PROXY:
		return "Use Proxy";
	case Status::HTTP_TEMPORARY_REDIRECT:
		return "Temporary Redirect";
	case Status::HTTP_PERMANENT_REDIRECT:
		return "Permanent Redirect";
	case Status::HTTP_BAD_REQUEST:
		return "Bad Request";
	case Status::HTTP_UNAUTHORIZED:
		return "Unauthorized";
	case Status::HTTP_PAYMENT_REQUIRED:
		return "Payment Required";
	case Status::HTTP_FORBIDDEN:
		return "Forbidden";
	case Status::HTTP_NOT_FOUND:
		return "Not Found";
	case Status::HTTP_METHOD_NOT_ALLOWED:
		return "Method Not Allowed";
	case Status::HTTP_NOT_ACCEPTABLE:
		return "Not Acceptable";
	case Status::HTTP_PROXY_AUTHENTICATION_REQUIRED:
		return "Proxy Authentication Required";
	case Status::HTTP_REQUEST_TIMEOUT:
		return "Request Timeout";
	case Status::HTTP_CONFLICT:
		return "Conflict";
	case Status::HTTP_GONE:
		return "Gone";
	case Status::HTTP_LENGTH_REQUIRED:
		return "Length Required";
	case Status::HTTP_PRECONDITION_FAILED:
		return "Precondition Failed";
	case Status::HTTP_CONTENT_TOO_LARGE:
		return "Content Too Large";
	case Status::HTTP_URI_TOO_LONG:
		return "URI Too Long";
	case Status::HTTP_UNSUPPORTED_MEDIA_TYPE:
		return "Unsupported Media Type";
	case Status::HTTP_RANGE_NOT_SATISFIABLE:
		return "Range Not Satisfiable";
	case Status::HTTP_EXPECTATION_FAILED:
		return "Expectation Failed";
	case Status::HTTP_MISDIRECTED_REQUEST:
		return "Misdirected Request";
	case Status::HTTP_UNPROCESSABLE_CONTENT:
		return "Unprocessable Content";
	case Status::HTTP_LOCKED:
		return "Locked";
	case Status::HTTP_FAILED_DEPENDENCY:
		return "Failed Dependency";
	case Status::HTTP_TOO_EARLY:
		return "Too Early";
	case Status::HTTP_UPGRADE_REQUIRED:
		return "Upgrade Required";
	case Status::HTTP_PRECONDITION_REQUIRED:
		return "Precondition Required";
	case Status::HTTP_TOO_MANY_REQUESTS:
		return "Too Many Requests";
	case Status::HTTP_REQUEST_HEADER_FIELDS_TOO_LARGE:
		return "Request Header Fields Too Large";
	case Status::HTTP_UNAVAILABLE_FOR_LEGAL_REASONS:
		return "Unavailable For Legal Reasons";
	case Status::HTTP_INTERNAL_SERVER_ERROR:
		return "Internal Server Error";
	case Status::HTTP_NOT_IMPLEMENTED:
		return "Not Implemented";
	case Status::HTTP_BAD_GATEWAY:
		return "Bad Gateway";
	case Status::HTTP_SERVICE_UNAVAILABLE:
		return "Service Unavailable";
	case Status::HTTP_GATEWAY_TIMEOUT:
		return "Gateway Timeout";
	case Status::HTTP_HTTP_VERSION_NOT_SUPPORTED:
		return "HTTP Version Not Supported";
	case Status::HTTP_VARIANT_ALSO_NEGOTIATES:
		return "Variant Also Negotiates";
	case Status::HTTP_INSUFFICIENT_STORAGE:
		return "Insufficient Storage";
	case Status::HTTP_LOOP_DETECTED:
		return "Loop Detected";
	case Status::HTTP_NOT_EXTENDED:
		return "Not Extended";
	case Status::HTTP_NETWORK_AUTHENTICATION_REQUIRED:
		return "Network Authentication Required";
	default:
		return "";
	}
}
}
