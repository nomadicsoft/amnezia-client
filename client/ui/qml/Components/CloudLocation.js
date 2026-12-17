.pragma library

function flag(details) {
    const code = details && details.country
    return typeof code === "string" && /^[A-Z]{2}$/.test(code) ? code : ""
}

function description(details) {
    if (!details)
        return ""
    return [details.location, details.vendor].filter(Boolean).join(" · ")
}
